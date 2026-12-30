#include "ring_io.hpp"

namespace drivers::usb::xhci {

    bool enqueue_command(
        RingMemory& r,
        const Trb& command,
        uint64_t& address
    ) {
        address = 0;

        if (!r.prepared
            || r.pending_command
            || r.command_enqueue >= COMMAND_LINK_INDEX
            || !r.command.data()
            || !r.command.device_address()
            || (command.control & TRB_CYCLE)
		) {

            return false;
        }

        switch (trb_type(command.control)) {
            case TrbType::NoOpCommand:
            case TrbType::EnableSlot:
            case TrbType::AddressDevice:
			case TrbType::DisableSlot:
			case TrbType::EvaluateContext:
            case TrbType::ConfigureEndpoint:
            case TrbType::ResetEndpoint:
            case TrbType::StopEndpoint:
                break;

            default:
                return false;
        }

        auto* ring = static_cast<volatile Trb*>(
            r.command.data()
        );

        const unsigned index =
            r.command_enqueue;

        const uint32_t cycle =
            r.command_cycle ? TRB_CYCLE : 0;

        auto& slot = ring[index];

        if (trb_cycle(slot.control)
            == r.command_cycle) {

            return false;
        }

        const bool wraps =
            index + 1 == COMMAND_LINK_INDEX;

        if (wraps) {
            auto& link = ring[COMMAND_LINK_INDEX];

            if (link.parameter
                    != r.command.device_address()
                || link.status != 0
                || (link.control & ~TRB_CYCLE)
                    != (trb_type_bits(TrbType::Link)
                        | TRB_TOGGLE_CYCLE)
                || trb_cycle(link.control)
                    == r.command_cycle) {

                return false;
            }

            // Publish the link before exposing the
            // final command that allows the
            // controller to reach it.
            link.control =
                trb_type_bits(TrbType::Link)
                | TRB_TOGGLE_CYCLE
                | cycle;
        }

        slot.parameter = command.parameter;
        slot.status = command.status;

        asm volatile("mfence" ::: "memory");

        // Publish ownership last.
        slot.control =
            command.control | cycle;

        address =
            r.command.device_address()
            + uint64_t(index) * sizeof(Trb);

        r.pending_command = address;

        if (wraps) {
            r.command_enqueue = 0;
            r.command_cycle = !r.command_cycle;
        } else {
            ++r.command_enqueue;
        }

        // Make the command visible before the
        // caller writes the doorbell.
        asm volatile("mfence" ::: "memory");

        return true;
    }

    bool complete_command(
        RingMemory& r,
        const Trb& event
    ) {
        if (!r.prepared
            || !r.pending_command
            || trb_type(event.control)
                != TrbType::CommandCompletion
            || event.parameter
                != r.pending_command) {

            return false;
        }

        r.pending_command = 0;

        return true;
    }

    EventRead consume_event(
        RingMemory& r,
        Trb& event
    ) {
        if (!r.prepared
            || !r.event.data()
            || r.event_dequeue >= TRBS_PER_PAGE) {

            return EventRead::Invalid;
        }

        auto* ring =
            static_cast<volatile const Trb*>(
                r.event.data()
            );

        const auto& slot =
            ring[r.event_dequeue];

        const uint32_t control =
            slot.control;

        if (trb_cycle(control)
            != r.event_cycle) {

            return EventRead::Empty;
        }

        asm volatile("lfence" ::: "memory");

        event.parameter = slot.parameter;
        event.status = slot.status;
        event.control = control;

        if (++r.event_dequeue == TRBS_PER_PAGE) {
            r.event_dequeue = 0;
            r.event_cycle = !r.event_cycle;
        }

        return EventRead::Ready;
    }

}