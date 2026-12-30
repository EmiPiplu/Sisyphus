#pragma once

#include "trb.hpp"

#include <memory/dma.hpp>
#include <memory/physical.hpp>

namespace drivers::usb::xhci {

    inline constexpr unsigned TRBS_PER_PAGE =
        memory::physical::PAGE_SIZE
        / sizeof(Trb);

    inline constexpr unsigned COMMAND_LINK_INDEX =
        TRBS_PER_PAGE - 1;

    struct alignas(16) EventRingSegment {
        uint64_t base;
        uint32_t size;
        uint32_t reserved;
    };

    static_assert(sizeof(EventRingSegment) == 16);

    static_assert(
        offsetof(EventRingSegment, size) == 8
    );

    struct RingMemory {

        memory::dma::Page command;
        memory::dma::Page event;
        memory::dma::Page erst;

        unsigned command_enqueue = 0;
        unsigned event_dequeue = 0;

        bool command_cycle = true;
        bool event_cycle = true;

        bool prepared = false;
    };

    bool prepare_ring_memory(
        RingMemory& rings,
        uint64_t exclusive_limit
    );

    bool release_unpublished_rings(
        RingMemory& rings
    );

}