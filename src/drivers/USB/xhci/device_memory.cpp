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

        // Only prepare memory for controllers
        // which were successfully reset.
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

        const uint64_t limit =
            c.dma64
                ? memory::dma::LIMIT_64BIT
                : memory::dma::LIMIT_32BIT;

        // Allocate the Device Context Base
        // Address Array.
        bool ok = memory::dma::allocate_page(
            m.dcbaa,
            limit
        );

        // Allocate scratchpad structures only
        // when required by the controller.
        if (ok && m.scratchpad_count) {

            ok = memory::dma::allocate_page(
                m.scratchpad_array,
                limit
            );

            for (unsigned i = 0;
                ok && i < m.scratchpad_count;
                ++i) {

                ok = memory::dma::allocate_page(
                    m.scratchpads[i],
                    limit
                );
            }
        }

        if (ok) {
			ok = prepare_ring_memory(
				m.rings,
				limit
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
            "xHCI %u: DCBAA phys=%016llx, entries=%u",
            index,
            (unsigned long long)m.dcbaa.physical,
            unsigned(m.slots) + 1
        );

        KLog(
            LogLevel::Info,
            "  Scratchpads=%u array phys=%016llx",
            unsigned(m.scratchpad_count),
            (unsigned long long)
                m.scratchpad_array.physical
        );

		KLog(
			LogLevel::Info,
			"  Command=%016llx Event=%016llx ERST=%016llx",
			(unsigned long long)m.rings.command.physical,
			(unsigned long long)m.rings.event.physical,
			(unsigned long long)m.rings.erst.physical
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
                "DMA page self-test FAILED; xHCI memory skipped"
            );

            return;
        }

        KLog(
            LogLevel::Ok,
            "DMA page self-test PASSED"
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

    const DeviceMemory* device_memory_at(
        unsigned index
    ) {
        if (index >= count()
            || index >= MAX_CONTROLLERS) {

            return nullptr;
        }

        return &storage[index];
    }

}