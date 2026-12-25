#include "internal.hpp"
#include <arch/x86_64/interrupts/apic.hpp>
#include <boot/sentinel/interrupt_topology.hpp>
#include <boot/sentinel/boot_protocol.hpp>

namespace x86_64::smp {

    using namespace detail;

    static Processor processors[MAX_PROCESSORS] {};
    static uint32_t processor_count = 0;

    const char* discover(
        const boot::InterruptTopology& topology,
        const apic::Info& local
    ) {
        if (processor_count) {
            return "SMP discovery already completed";
        }

        if (!local.bsp ||
            local.mode == apic::Mode::Disabled) {
            return "SMP discovery requires the BSP";
        }

        if (!topology.processors ||
            !topology.processor_count ||
            topology.processor_count > MAX_PROCESSORS) {
            return "Invalid processor inventory";
        }

        const uint8_t* bsp_record = nullptr;
        uint32_t enabled = 0;

        for (uint32_t i = 0;
             i < topology.processor_count; ++i) {

            const auto* record =
                topology.processors + i * 16;

            const uint32_t flags =
                boot::read_u32(record + 8);

            if (!(flags & 1u)) {
                continue;
            }

            ++enabled;

            if (boot::read_u32(record) == local.id) {
                bsp_record = record;
            }
        }

        if (!bsp_record) {
            return "BSP missing from enabled processors";
        }

        if (enabled != topology.enabled_processor_count) {
            return "Enabled processor count mismatch";
        }

        processors[0] = {
            local.id,
            boot::read_u32(bsp_record + 4),
            State::Online
        };

        uint32_t next = 1;

        for (uint32_t i = 0;
             i < topology.processor_count; ++i) {

            const auto* record =
                topology.processors + i * 16;

            if (!(boot::read_u32(record + 8) & 1u) ||
                record == bsp_record) {
                continue;
            }

            processors[next++] = {
                boot::read_u32(record),
                boot::read_u32(record + 4),
                State::Offline
            };
        }

        processor_count = next;

        return nullptr;
    }

    uint32_t count() {
        return processor_count;
    }

    const Processor* processor_at(uint32_t index) {
        if (index >= processor_count) {
            return nullptr;
        }

        return &processors[index];
    }

    namespace detail {

        void mark_online(uint32_t index) {
            processors[index].state = State::Online;
        }

    }

}
