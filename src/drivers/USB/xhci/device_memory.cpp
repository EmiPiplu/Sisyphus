#include "device_memory.hpp"

#include "xhci.hpp"
#include "reset.hpp"

#include <kernel/log/log.hpp>

namespace drivers::usb::xhci {

    using kernel::KLog;
    using kernel::LogLevel;

    static constinit DeviceMemory
        storage[MAX_CONTROLLERS] {};

    static bool release_unpublished(
        DeviceMemory& m
    ) {
        bool ok = release_unpublished_rings(
            m.rings
        );

        for (unsigned i = 0;
             i < m.scratchpad_count;
             ++i) {

            ok &= memory::dma::release_page(
                m.scratchpads[i]
            );
        }

        ok &= memory::dma::release_page(
            m.scratchpad_array
        );

        ok &= memory::dma::release_page(
            m.dcbaa
        );

        return ok;
    }

    static bool prepare_one(
        unsigned index,
        const Controller& c,
        const ResetResult& reset
    ) {
        auto& m = storage[index];

        if (reset.state != ResetState::Ready
            || !(reset.page_size_mask & 1u)
            || !c.max_slots
            || (c.context_bytes != 32
                && c.context_bytes != 64)
            || c.scratchpads > MAX_SCRATCHPADS) {

            m.state = MemoryState::Skipped;

            KLog(
                LogLevel::Warn,
                "xHCI %u: unsupported or not reset-ready",
                index
            );

            return false;
        }

        m.slots = c.max_slots;
        m.scratchpad_count = c.scratchpads;

        const auto& a = c.function.address;

        const uint16_t rid = uint16_t(
            (uint16_t(a.bus) << 8) |
            (uint16_t(a.device) << 3) |
            uint16_t(a.function)
        );

        m.dma = memory::dma::attach(
            {a.segment, rid},
            c.dma64 ? 64u : 32u
        );

        if (!m.dma.ready()) {
            m.state = MemoryState::Skipped;

            KLog(
                LogLevel::Warn,
                "xHCI %u: DMA unavailable: %s",
                index,
                m.dma.detail()
            );

            return false;
        }

        KLog(
            LogLevel::Info,
            "xHCI %u: DMA backend: %s",
            index,
            m.dma.detail()
        );

        // Allocate the Device Context Base
        // Address Array.
        bool ok = memory::dma::allocate_page(
            m.dcbaa,
            m.dma
        );

        // Allocate scratchpad structures only
        // when required by the controller.
        if (ok && m.scratchpad_count) {

            ok = memory::dma::allocate_page(
                m.scratchpad_array,
                m.dma
            );

            for (unsigned i = 0;
                 ok && i < m.scratchpad_count;
                 ++i) {

                ok = memory::dma::allocate_page(
                    m.scratchpads[i],
                    m.dma
                );
            }
        }

        if (ok) {
            ok = prepare_ring_memory(
                m.rings,
                m.dma
            );
        }

        if (!ok) {
            m.state = MemoryState::Failed;

            const bool reclaimed =
                release_unpublished(m);

            KLog(
                LogLevel::Warn,
                "xHCI %u: DMA preparation failed; cleanup=%s",
                index,
                reclaimed ? "OK" : "INCOMPLETE"
            );

            return false;
        }

        m.state = MemoryState::Prepared;

        KLog(
            LogLevel::Info,
            "xHCI %u: DCBAA DMA=%016llx, entries=%u",
            index,
            (unsigned long long)
                m.dcbaa.device_address(),
            unsigned(m.slots) + 1
        );

        KLog(
            LogLevel::Info,
            "  Scratchpads=%u array DMA=%016llx",
            unsigned(m.scratchpad_count),
            (unsigned long long)
                m.scratchpad_array.device_address()
        );

        KLog(
            LogLevel::Info,
            "  Command=%016llx Event=%016llx ERST=%016llx",

            (unsigned long long)
                m.rings.command.device_address(),

            (unsigned long long)
                m.rings.event.device_address(),

            (unsigned long long)
                m.rings.erst.device_address()
        );

        KLog(
            LogLevel::Ok,
            "  Ring layout verified: CMD=%u EVT=%u",
            unsigned(COMMAND_LINK_INDEX),
            unsigned(TRBS_PER_PAGE)
        );

        KLog(
            LogLevel::Ok,
            "  %u pages reserved; DMA pointers unpublished",
            4u
                + unsigned(m.scratchpad_count)
                + (m.scratchpad_count ? 1u : 0u)
        );

        return true;
    }

    void prepare_device_memory() {
        if (!memory::dma::self_test()) {

            KLog(
                LogLevel::Warn,
                "DMA backing self-test FAILED; xHCI memory skipped"
            );

            return;
        }

        KLog(
            LogLevel::Ok,
            "DMA backing self-test PASSED"
        );

        unsigned prepared = 0;

        const unsigned total = count();

        for (unsigned i = 0;
             i < total && i < MAX_CONTROLLERS;
             ++i) {

            if (storage[i].state ==
                MemoryState::Prepared) {

                ++prepared;
                continue;
            }

            if (storage[i].state !=
                MemoryState::NotAttempted) {

                continue;
            }

            const auto* c =
                controller_at(i);

            const auto* reset =
                reset_at(i);

            if (!c || !reset) {

                storage[i].state =
                    MemoryState::Skipped;

                continue;
            }

            if (prepare_one(i, *c, *reset)) {
                ++prepared;
            }
        }

        KLog(
            prepared == total
                ? LogLevel::Ok
                : LogLevel::Warn,
            "xHCI memory: %u/%u controllers prepared (halted)",
            prepared,
            total
        );
    }

    DeviceMemory* device_memory_at(
        unsigned index
    ) {
        if (index >= count()
            || index >= MAX_CONTROLLERS) {

            return nullptr;
        }

        return &storage[index];
    }

}