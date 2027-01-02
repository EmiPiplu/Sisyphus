#pragma once

#include <stdint.h>

namespace drivers::nvme {

    struct QueueAllocation {
        bool attempted = false;
        bool ready = false;

        uint32_t submission_count = 0;
        uint32_t completion_count = 0;
    };

    void negotiate_io_queues();

    const QueueAllocation* queue_allocation_at(
        uint32_t index
    );

}