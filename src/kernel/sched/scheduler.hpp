#pragma once

#include <stdint.h>
#include <stddef.h>

namespace kernel::scheduler {

    using Entry = void (*)();
    using ThreadId = uint32_t;

	inline constexpr ThreadId MAX_KERNEL_THREADS = 64;

	inline constexpr size_t KERNEL_STACK_BYTES =
		64 * 1024;

    inline constexpr ThreadId INVALID_THREAD =
        UINT32_MAX;

    // BSP-only, before AP startup.
    bool initialise();

    // AP-only, before entering the permanent idle loop.
    bool register_ap();

    // AP idle context only, with IF clear.
    bool ap_idle_work();

    // BSP idle context only. Threads are pinned.
    ThreadId create(Entry entry);

    ThreadId create_on(
        uint32_t cpu_index,
        Entry entry
    );

    void yield();

    bool finished(ThreadId id);

    ThreadId current_id();

    bool enable_preemption();

    uint64_t timer_switch_count();

    bool reap(ThreadId id);

    bool sleep_until(uint64_t deadline_ns);

    bool sleep_for_ns(uint64_t duration_ns);

    uint64_t wake_count();

	bool enable_ap_preemption();

	bool local_preemption_enabled();

	uint64_t timer_switch_count_on(
		uint32_t index
	);

}