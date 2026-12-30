#include "slots.hpp"
#include "ring_io.hpp"

#include <arch/x86_64/paging/paging.hpp>
#include <kernel/log/log.hpp>
#include <kernel/time/clocksource.hpp>
#include <lib/memory.hpp>

namespace drivers::usb::xhci {

    namespace {

        using kernel::KLog;
        using kernel::LogLevel;

        namespace time = kernel::time;
        namespace dma = memory::dma;

        constexpr unsigned LIMIT = 256;

        constexpr uint64_t COMMAND_TIMEOUT_NS =
            1'000'000'000ull;

        // Changes which may invalidate an existing
        // device connection or slot association.
        constexpr uint32_t INVALIDATE =
              (1u << 17)
            | (1u << 18)
            | (1u << 19)
            | (1u << 20)
            | (1u << 21)
            | (1u << 23);

        enum class Command : uint8_t {
            None,
            Enable,
            Disable
        };

        struct Pending {
            Command kind = Command::None;

            unsigned port = 0;
            unsigned slot = 0;

            bool cancelled = false;

            uint64_t since = 0;
        };

        struct PortSlot {
            dma::Page context;

            unsigned slot = 0;
            unsigned slot_type = 0;

            bool wanted = false;
            bool retire = false;
            bool no_slots = false;
        };

        struct SlotService {
            bool ready = false;

            uint64_t doorbell = 0;

            Pending pending{};

            PortSlot ports[LIMIT]{};

            // Slot ID -> root port.
            // Zero means unassigned.
            uint8_t owner[LIMIT]{};
        };

        static constinit SlotService
            services[MAX_CONTROLLERS]{};

        static bool attempted = false;

        void fence() {
            asm volatile("mfence" ::: "memory");
        }

        volatile uint64_t* dcbaa(DeviceMemory& m) {
            return static_cast<volatile uint64_t*>(
                m.dcbaa.data()
            );
        }

        bool prepare_one(
            const boot::BootSnapshot& snapshot,
            const Controller& c,
            DeviceMemory& m,
            SlotService& s
        ) {
            if (
                !m.dma.ready()
                || !m.dcbaa.data()
                || !m.slots
                || m.slots >= LIMIT
                || !c.doorbell_offset
                || (c.doorbell_offset & 3u)
                || c.mmio_physical >
                    UINT64_MAX - c.doorbell_offset
            ) {
                return false;
            }

            const uint64_t physical =
                c.mmio_physical + c.doorbell_offset;

            uint64_t page = 0;

            if (
                !x86_64::paging::map_mmio_page(
                    snapshot,
                    physical & ~0xfffull,
                    page
                )
            ) {
                return false;
            }

            s.doorbell =
                page + (physical & 0xfffull);

            // All device entries should be empty.
            // Entry zero is reserved for scratchpads.
            for (
                unsigned id = 1;
                id <= m.slots;
                ++id
            ) {
                if (dcbaa(m)[id] != 0) {
                    return false;
                }
            }

            // Reserve one context page per root port.
            for (
                unsigned p = 1;
                p <= c.max_ports;
                ++p
            ) {
                if (
                    !dma::allocate_page(
                        s.ports[p].context,
                        m.dma
                    )
                ) {
                    return false;
                }
            }

            s.ready = true;

            return true;
        }

        const char* submit(
            unsigned index,
            DeviceMemory& m,
            SlotService& s,
            Command kind,
            unsigned p
        ) {
            auto& port = s.ports[p];

            Trb trb{};

            if (kind == Command::Enable) {

                trb.control =
                    trb_type_bits(TrbType::EnableSlot)
                    | (uint32_t(port.slot_type) << 16);

            } else {

                trb.control =
                    trb_type_bits(TrbType::DisableSlot)
                    | (uint32_t(port.slot) << 24);

            }

            uint64_t address = 0;

            if (
                !enqueue_command(
                    m.rings,
                    trb,
                    address
                )
            ) {
                return "slot command enqueue failed";
            }

            s.pending.kind = kind;
            s.pending.port = p;
            s.pending.slot = port.slot;
            s.pending.cancelled = false;

            s.pending.since =
                time::monotonic_ns();

            // Publish DMA writes before notifying
            // the controller.
            fence();

            *reinterpret_cast<volatile uint32_t*>(
                s.doorbell
            ) = 0;

            KLog(
                LogLevel::Debug,
                "xHCI %u P%u: %s submitted TRB=%016llx",
                index,
                p,
                kind == Command::Enable
                    ? "Enable Slot"
                    : "Disable Slot",
                (unsigned long long)address
            );

            return nullptr;
        }

    }

    void prepare_slot_service(
        const boot::BootSnapshot& snapshot
    ) {
        if (attempted) {
            return;
        }

        attempted = true;

        for (
            unsigned i = 0;
            i < count();
            ++i
        ) {
            const auto* c = controller_at(i);
            auto* m = device_memory_at(i);

            if (
                !c
                || !m
                || m->state != MemoryState::Published
            ) {
                continue;
            }

            auto& s = services[i];

            if (
                !prepare_one(
                    snapshot,
                    *c,
                    *m,
                    s
                )
            ) {
                bool reclaimed = true;

                for (
                    unsigned p = 1;
                    p <= c->max_ports;
                    ++p
                ) {
                    reclaimed &= dma::release_page(
                        s.ports[p].context
                    );
                }

                KLog(
                    LogLevel::Warn,
                    "xHCI %u: slot service unavailable; cleanup=%s",
                    i,
                    reclaimed ? "OK" : "INCOMPLETE"
                );

                continue;
            }

            KLog(
                LogLevel::Ok,
                "xHCI %u: DB0 mapped; %u root-port contexts reserved",
                i,
                unsigned(c->max_ports)
            );
        }
    }

    void observe_slot_port(
        unsigned index,
        unsigned port,
        const SupportedProtocol& protocol,
        const PortStatus& status,
        bool usb2_ready
    ) {
        auto& s = services[index];

        if (!s.ready) {
            return;
        }

        auto& p = s.ports[port];

        const bool live =
            status.connected()
            && status.powered()
            && status.enabled()
            && !status.resetting()
            && !status.overcurrent()
            && !status.cold_attach()
            && status.speed_id() != 0
            && (
                protocol.major == 3
                || (
                    protocol.major == 2
                    && usb2_ready
                )
            );

        const bool changed =
            (status.changes() & INVALIDATE) != 0;

        if (!live || changed) {

            if (p.slot) {
                p.retire = true;
            }

            if (
                s.pending.kind == Command::Enable
                && s.pending.port == port
            ) {
                s.pending.cancelled = true;
            }

            p.no_slots = false;
        }

        p.wanted =
            live
            && !changed
            && status.link_state() == 0;

        p.slot_type = protocol.slot_type;
    }

    const char* service_slot_commands(
        unsigned index,
        const Controller& c,
        DeviceMemory& m
    ) {
        auto& s = services[index];

        if (!s.ready) {
            return nullptr;
        }

        if (!time::healthy()) {
            return "slot command clock unhealthy";
        }

        // Only one outstanding command per controller.
        if (s.pending.kind != Command::None) {

            if (!m.rings.pending_command) {
                return "slot command tracking lost";
            }

            if (
                time::monotonic_ns() - s.pending.since
                >= COMMAND_TIMEOUT_NS
            ) {
                KLog(
                    LogLevel::Warn,
                    "xHCI %u P%u: slot command timeout",
                    index,
                    s.pending.port
                );

                return "slot command timeout";
            }

            return nullptr;
        }

        if (m.rings.pending_command) {
            return "unowned pending command";
        }

        // Retire old device identities before
        // allocating any new slots.
        for (
            unsigned p = 1;
            p <= c.max_ports;
            ++p
        ) {
            auto& port = s.ports[p];

            if (port.slot && port.retire) {

                if (
                    port.slot > m.slots
                    || s.owner[port.slot] != p
                    || dcbaa(m)[port.slot] !=
                        port.context.device_address()
                ) {
                    return "invalid slot ownership";
                }

                return submit(
                    index,
                    m,
                    s,
                    Command::Disable,
                    p
                );
            }
        }

        unsigned used = 0;

        for (
            unsigned id = 1;
            id <= m.slots;
            ++id
        ) {
            used += s.owner[id] != 0;
        }

        if (used == m.slots) {
            return nullptr;
        }

        // Find a ready root port without a slot.
        for (
            unsigned p = 1;
            p <= c.max_ports;
            ++p
        ) {
            auto& port = s.ports[p];

            if (
                port.wanted
                && !port.slot
                && !port.no_slots
            ) {
                if (
                    port.slot_type > 31
                    || !port.context.allocated()
                    || !port.context.device_address()
                ) {
                    return "invalid context or slot type";
                }

                return submit(
                    index,
                    m,
                    s,
                    Command::Enable,
                    p
                );
            }
        }

        return nullptr;
    }

    const char* complete_slot_command(
        unsigned index,
        const Controller& c,
        DeviceMemory& m,
        const Trb& event
    ) {
        auto& s = services[index];

        const Pending pending = s.pending;

        if (
            !s.ready
            || pending.kind == Command::None
            || !pending.port
            || pending.port > c.max_ports
            || !complete_command(m.rings, event)
        ) {
            return "unexpected command completion";
        }

        auto& port = s.ports[pending.port];

        const unsigned cc =
            event.status >> 24;

        const unsigned slot =
            event.control >> 24;

        s.pending = {};

        // Completion code 9: No Slots Available.
        if (
            pending.kind == Command::Enable
            && cc == 9
            && slot == 0
        ) {
            port.no_slots = !pending.cancelled;

            KLog(
                LogLevel::Warn,
                "xHCI %u P%u: no device slots available",
                index,
                pending.port
            );

            return nullptr;
        }

        // Completion code 1: Success.
        if (
            cc != 1
            || !slot
            || slot > m.slots
        ) {
            KLog(
                LogLevel::Warn,
                "xHCI %u P%u: slot completion CC=%u slot=%u",
                index,
                pending.port,
                cc,
                slot
            );

            return "slot command failed";
        }

        if (pending.kind == Command::Enable) {

            if (
                port.slot
                || s.owner[slot]
                || dcbaa(m)[slot]
            ) {
                return "duplicate slot assignment";
            }

            // Prepare a clean Output Device Context.
            memset(
                port.context.data(),
                0,
                memory::physical::PAGE_SIZE
            );

            fence();

            // Associate the context with the newly
            // allocated hardware slot.
            dcbaa(m)[slot] =
                port.context.device_address();

            fence();

            port.slot = slot;

            s.owner[slot] =
                uint8_t(pending.port);

            port.retire =
                pending.cancelled
                || !port.wanted;

            KLog(
                LogLevel::Ok,
                "xHCI %u P%u: slot %u enabled%s",
                index,
                pending.port,
                slot,
                port.retire ? " (retiring)" : ""
            );

            return nullptr;
        }

        if (
            pending.kind != Command::Disable
            || slot != pending.slot
            || port.slot != slot
            || s.owner[slot] != pending.port
            || dcbaa(m)[slot] !=
                port.context.device_address()
        ) {
            return "disable slot completion mismatch";
        }

        // The controller has confirmed that the
        // slot is disabled.
        dcbaa(m)[slot] = 0;

        fence();

        s.owner[slot] = 0;

        port.slot = 0;
        port.retire = false;

        // A newly freed slot may satisfy a port
        // previously waiting for resources.
        for (
            unsigned p = 1;
            p <= c.max_ports;
            ++p
        ) {
            s.ports[p].no_slots = false;
        }

        KLog(
            LogLevel::Ok,
            "xHCI %u P%u: slot %u disabled",
            index,
            pending.port,
            slot
        );

        return nullptr;
    }

}