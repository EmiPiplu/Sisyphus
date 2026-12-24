#include <kernel/sched/scheduler.hpp>

#include <kernel/log/log.hpp>
#include <kernel/panic/panic.hpp>

namespace selftest {

    namespace sched = kernel::scheduler;

    static uint32_t trace = 0;

    static void record(uint32_t event) {
        trace = (trace << 4) | event;

        kernel::KLog(
            kernel::LogLevel::Debug,
            "Thread %u: event %u",
            sched::current_id(),
            event
        );
    }

    static void worker_a() {
        volatile uint64_t cookie =
            0xAABBCCDDEEFF0011ull;

        record(1);

        sched::yield();

        if (cookie != 0xAABBCCDDEEFF0011ull) {
            kernel::panic(
                "Worker A stack corrupted"
            );
        }

        record(3);
    }

    static void worker_b() {
        volatile uint64_t cookie =
            0x1122334455667788ull;

        record(2);

        sched::yield();

        if (cookie != 0x1122334455667788ull) {
            kernel::panic(
                "Worker B stack corrupted"
            );
        }

        record(4);
    }

    void scheduler() {
        trace = 0;

        const auto a = sched::create(worker_a);
        const auto b = sched::create(worker_b);

        if (a == sched::INVALID_THREAD ||
            b == sched::INVALID_THREAD) {
            kernel::panic(
                "Failed to create test threads"
            );
        }

        sched::yield();

        if (trace != 0x12 ||
            sched::current_id() != 0 ||
            sched::finished(a) ||
            sched::finished(b)) {

            kernel::panic(
                "First scheduling round failed"
            );
        }

        sched::yield();

        if (trace != 0x1234 ||
            sched::current_id() != 0 ||
            !sched::finished(a) ||
            !sched::finished(b)) {

            kernel::panic(
                "Second scheduling round failed"
            );
        }

        sched::yield();

        if (sched::current_id() != 0 ||
            trace != 0x1234) {

            kernel::panic(
                "Bootstrap-only scheduling failed"
            );
        }

		if (!sched::reap(a) ||
			!sched::reap(b)) {

			kernel::panic(
				"Failed to reap test threads"
			);
		}

        kernel::KLog(
            kernel::LogLevel::Ok,
            "Kernel thread self-test PASSED"
        );
    }

}