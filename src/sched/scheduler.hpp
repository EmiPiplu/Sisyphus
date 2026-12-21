#pragma once

#include <stdint.h>

namespace kernel::scheduler {

    using Entry = void (*)();
    using ThreadId = uint32_t;

    inline constexpr ThreadId INVALID_THREAD =
        UINT32_MAX;

    bool initialise();

    ThreadId create(Entry entry);

    void yield();

    bool finished(ThreadId id);

    ThreadId current_id();

}