#include "transport.hpp"
#include "registers.hpp"

#include <arch/x86_64/paging/paging.hpp>
#include <kernel/log/log.hpp>
#include <kernel/time/clocksource.hpp>

namespace drivers::nvme {
    namespace {

        namespace reg = registers;

        using kernel::KLog;
        using kernel::LogLevel;

        constexpr uint64_t COMMAND_TIMEOUT_NS =
            10000000000ull;

        bool running(const Controller& c) {
            uint32_t cc = 0;
            uint32_t status = 0;

            return reg::read32(c, reg::CC, cc) &&
                   cc != UINT32_MAX &&
                   (cc & reg::CC_EN) &&
                   !(cc & reg::CC_SHN_MASK) &&
                   reg::read32(c, reg::CSTS, status) &&
                   status != UINT32_MAX &&
                   (status & reg::CSTS_RDY) &&
                   !(status & (
                       reg::CSTS_CFS |
                       reg::CSTS_SHST_MASK
                   ));
        }

        bool map_doorbell(
            const boot::BootSnapshot& snapshot,
            const Controller& c,
            uint32_t offset,
            uint64_t& out
        ) {
            if (!c.mmio_physical ||
                (c.mmio_physical & 0xFFF) ||
                (offset & 3u) ||
                c.mmio_physical > UINT64_MAX - offset) {

                return false;
            }

            const uint64_t address =
                c.mmio_physical + offset;

            uint64_t page = 0;

            if (!x86_64::paging::map_mmio_page(
                    snapshot,
                    address & ~0xFFFull,
                    page
                )) {

                return false;
            }

            out = page + (address & 0xFFF);

            return true;
        }

        bool mask_interrupts(const Controller& c) {
            pci::Function fn {};

            if (!pci::read_function(
                    c.function.address,
                    fn
                ) ||
                fn.vendor_id != c.function.vendor_id ||
                fn.device_id != c.function.device_id ||
                (fn.command & 6u) != 6u) {

                return false;
            }

            uint8_t offset = 0;

            const auto result =
                pci::find_capability(fn, 0x11, offset);

            if (result == pci::CapabilityResult::Malformed) {
                return false;
            }

            if (result == pci::CapabilityResult::Found) {
                uint32_t value = 0;

                // MSI-X Enable is bit 15 of the
                // Message Control register.
                if (!pci::read32(
                        fn.address,
                        offset,
                        value
                    ) ||
                    value == UINT32_MAX ||
                    (value & (1u << 31))) {

                    KLog(
                        LogLevel::Warn,
                        "NVMe: MSI-X enabled or unreadable; cannot poll safely"
                    );

                    return false;
                }
            }

            // Admin CQ uses interrupt vector zero.
            uint32_t mask = 0;

            return reg::write32(c, reg::INTMS, 1u) &&
                   reg::read32(c, reg::INTMS, mask) &&
                   (mask & 1u) &&
                   running(c);
        }

        bool quarantine(
            AdminQueue& q,
            uint32_t index,
            const char* reason
        ) {
            q.state = AdminState::Quarantined;
            q.detail = reason;

            KLog(
                LogLevel::Error,
                "NVMe %u: %s; DMA retained",
                unsigned(index),
                reason
            );

            return false;
        }

        uint16_t advance(
            uint16_t index,
            uint16_t depth
        ) {
            ++index;

            return index == depth
                ? 0
                : index;
        }

        void ring(
            uint64_t address,
            uint16_t value
        ) {
            *reinterpret_cast<volatile uint32_t*>(
                address
            ) = value;
        }

    }

    bool prepare_admin_transport(
        const boot::BootSnapshot& snapshot,
        uint32_t index
    ) {
        const auto* c = controller_at(index);
        auto* q = admin_at(index);

        if (!c ||
            !q ||
            q->state != AdminState::Ready) {

            return false;
        }

        if (q->sq_doorbell && q->cq_doorbell) {
            return true;
        }

        if (!running(*c) || !mask_interrupts(*c)) {
            KLog(
                LogLevel::Warn,
                "NVMe %u: cannot establish polled mode",
                unsigned(index)
            );

            return false;
        }

        const uint32_t stride =
            c->capabilities.doorbell_stride();

        uint64_t sq = 0;
        uint64_t cq = 0;

        if (!map_doorbell(
                snapshot,
                *c,
                reg::DOORBELL_BASE,
                sq
            ) ||
            !map_doorbell(
                snapshot,
                *c,
                reg::DOORBELL_BASE + stride,
                cq
            )) {

            KLog(
                LogLevel::Warn,
                "NVMe %u: doorbell mapping failed",
                unsigned(index)
            );

            return false;
        }

        q->sq_doorbell = sq;
        q->cq_doorbell = cq;

        KLog(
            LogLevel::Ok,
            "NVMe %u: admin transport ready; stride=%u",
            unsigned(index),
            unsigned(stride)
        );

        return true;
    }

    bool submit_admin(
        uint32_t index,
        Submission command,
        Completion& out
    ) {
        out = {};

        const auto* c = controller_at(index);
        auto* q = admin_at(index);

        if (!c ||
            !q ||
            q->state != AdminState::Ready ||
            !q->sq_doorbell ||
            !q->cq_doorbell ||
            q->in_flight ||
            !kernel::time::healthy()) {

            return false;
        }

        if (!running(*c) ||
            q->depth < 2 ||
            q->depth > 4096 / sizeof(Submission) ||
            q->sq_tail >= q->depth ||
            q->cq_head >= q->depth ||
            !q->submission.data() ||
            !q->completion.data()) {

            return quarantine(
                *q,
                index,
                "Invalid admin queue state"
            );
        }

        auto* sq = static_cast<Submission*>(
            q->submission.data()
        );

        auto* cq = static_cast<volatile const Completion*>(
            q->completion.data()
        );

        const auto& slot = cq[q->cq_head];

        if (bool(slot.status & 1u) == q->cq_phase) {
            return quarantine(
                *q,
                index,
                "Unexpected pending completion"
            );
        }

        const uint16_t cid = q->next_cid++;

        command.cdw0 =
            (command.cdw0 & 0xFFFFu) |
            (uint32_t(cid) << 16);

        sq[q->sq_tail] = command;

        q->in_flight = true;

        q->sq_tail = advance(
            q->sq_tail,
            q->depth
        );

        const uint64_t start =
            kernel::time::monotonic_ns();

        uint64_t last = start;
        uint32_t stagnant = 0;

        // Make the command and its associated DMA
        // buffer visible before notifying hardware.
        asm volatile("mfence" ::: "memory");

        ring(
            q->sq_doorbell,
            q->sq_tail
        );

        for (;;) {
            if (!running(*c)) {
                return quarantine(
                    *q,
                    index,
                    "Controller stopped during command"
                );
            }

            const uint16_t status = slot.status;

            if (bool(status & 1u) == q->cq_phase) {
                asm volatile("lfence" ::: "memory");

                out.result = slot.result;
                out.reserved = slot.reserved;
                out.sq_head = slot.sq_head;
                out.sq_id = slot.sq_id;
                out.cid = slot.cid;
                out.status = status;

                if (out.sq_id != 0 ||
                    out.cid != cid ||
                    out.sq_head != q->sq_tail) {

                    return quarantine(
                        *q,
                        index,
                        "Unexpected admin completion"
                    );
                }

                q->cq_head = advance(
                    q->cq_head,
                    q->depth
                );

                if (q->cq_head == 0) {
                    q->cq_phase = !q->cq_phase;
                }

                asm volatile("mfence" ::: "memory");

                ring(
                    q->cq_doorbell,
                    q->cq_head
                );

                q->in_flight = false;

                return true;
            }

            const uint64_t now =
                kernel::time::monotonic_ns();

            if (!kernel::time::healthy() ||
                now < last ||
                now - start >= COMMAND_TIMEOUT_NS) {

                return quarantine(
                    *q,
                    index,
                    "Admin command timeout"
                );
            }

            if (now == last) {
                if (++stagnant >= 1000000) {
                    return quarantine(
                        *q,
                        index,
                        "Admin clock stalled"
                    );
                }
            } else {
                stagnant = 0;
            }

            last = now;

            asm volatile("pause");
        }
    }

}