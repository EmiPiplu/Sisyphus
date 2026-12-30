#include "rings.hpp"

namespace drivers::usb::xhci {

    static bool empty_trb(
        const Trb& trb
    ) {
        return trb.parameter == 0
            && trb.status == 0
            && trb.control == 0;
    }

    bool prepare_ring_memory(
        RingMemory& r,
        const memory::dma::Device& device
    ) {
        // Prevent accidental double allocation.
        if (r.command.allocated()
            || r.event.allocated()
            || r.erst.allocated()) {

            return false;
        }

        // The caller handles rollback if any
        // part of preparation fails.
        if (!memory::dma::allocate_page(
                r.command,
                device
            )
            || !memory::dma::allocate_page(
                r.event,
                device
            )
            || !memory::dma::allocate_page(
                r.erst,
                device
            )) {

            return false;
        }

        auto* command =
            static_cast<Trb*>(
                r.command.data()
            );

        auto* event =
            static_cast<Trb*>(
                r.event.data()
            );

        auto* erst =
            static_cast<EventRingSegment*>(
                r.erst.data()
            );

        // The final command TRB is a Link TRB.
        // Its destination remains unpublished.
        command[COMMAND_LINK_INDEX].control =
            trb_type_bits(TrbType::Link)
            | TRB_TOGGLE_CYCLE;

        // One event ring segment containing
        // 256 TRBs. Its address is not bound yet.
        erst[0].size = TRBS_PER_PAGE;

        // Validate all unused command TRBs.
        for (unsigned i = 0;
             i < COMMAND_LINK_INDEX;
             ++i) {

            if (!empty_trb(command[i])) {
                return false;
            }
        }

        // Validate the entire empty event ring.
        for (unsigned i = 0;
             i < TRBS_PER_PAGE;
             ++i) {

            if (!empty_trb(event[i])) {
                return false;
            }
        }

        // Verify the Link TRB and ERST template.
        if (command[COMMAND_LINK_INDEX].parameter != 0
            || command[COMMAND_LINK_INDEX].status != 0
            || command[COMMAND_LINK_INDEX].control !=
                (trb_type_bits(TrbType::Link)
                    | TRB_TOGGLE_CYCLE)
            || erst[0].base != 0
            || erst[0].size != TRBS_PER_PAGE
            || erst[0].reserved != 0) {

            return false;
        }

        r.command_enqueue = 0;
        r.event_dequeue = 0;

        r.command_cycle = true;
        r.event_cycle = true;

        r.prepared = true;

        return true;
    }

    bool release_unpublished_rings(
        RingMemory& r
    ) {
        r.prepared = false;

        bool ok = memory::dma::release_page(
            r.erst
        );

        ok &= memory::dma::release_page(
            r.event
        );

        ok &= memory::dma::release_page(
            r.command
        );

        return ok;
    }

}