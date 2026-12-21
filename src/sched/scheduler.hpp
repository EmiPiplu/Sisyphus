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

	bool enable_preemption();

	uint64_t timer_switch_count();

	bool reap(ThreadId id);

	bool sleep_until(uint64_t deadline_ns);

	bool sleep_for_ns(uint64_t duration_ns);

	uint64_t wake_count();

}