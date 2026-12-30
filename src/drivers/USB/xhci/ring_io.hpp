#pragma once

#include "rings.hpp"

namespace drivers::usb::xhci {

    enum class EventRead : uint8_t {
        Empty,
        Ready,
        Invalid
    };

    // BSP-only, one outstanding command.
    // The caller rings doorbell 0 after enqueueing.
    bool enqueue_command(
        RingMemory& r,
        const Trb& command,
        uint64_t& address
    );

    // Release the outstanding command only on
    // its matching completion event.
    bool complete_command(
        RingMemory& r,
        const Trb& event
    );

    // The caller must publish ERDP after draining.
    EventRead consume_event(
        RingMemory& r,
        Trb& event
    );

}