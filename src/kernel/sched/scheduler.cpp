#include <arch/x86_64/interrupts/vectors.hpp>
#include "scheduler.hpp"

#include <arch/x86_64/exceptions/exception_frame.hpp>
#include <arch/x86_64/cpu/gdt.hpp>
#include <arch/x86_64/interrupts/interrupts.hpp>
#include <arch/x86_64/cpu/registers.hpp>
#include <arch/x86_64/interrupts/apic.hpp>
#include <arch/x86_64/interrupts/interrupt_guard.hpp>
#include <kernel/panic/panic.hpp>
#include <kernel/time/clocksource.hpp>

#include <stddef.h>

inline void* operator new(
    size_t,
    void* address
) noexcept {
    return address;
}

namespace kernel::scheduler {

    using x86_64::ExceptionFrame;

	static bool preemption_enabled = false;

	static constexpr uint32_t QUANTUM_TICKS = 4;

	static uint32_t ticks_left = QUANTUM_TICKS;

	static uint64_t timer_switches = 0;

    static constexpr ThreadId MAX_THREADS = 4;

    static constexpr size_t STACK_BYTES =
        64 * 1024;

	static uint64_t wakeups = 0;

	enum class State {
		Empty,
		Runnable,
		Running,
		Sleeping,
		Finished
	};

    struct Thread {
		State state;

		Entry entry;

		ExceptionFrame* frame;

		uint64_t wake_deadline_ns;
	};

    static Thread threads[MAX_THREADS] {};

    alignas(16) static uint8_t
        stacks[MAX_THREADS - 1][STACK_BYTES];

    static ThreadId current = 0;

    static bool ready = false;

    static void yield_interrupt(
        const ExceptionFrame&
    ) {}

    static ExceptionFrame* select_next(
        ExceptionFrame* frame
    ) {
        auto& old = threads[current];

		if (old.state == State::Running) {
			old.frame = frame;

			old.state = State::Runnable;

		} else if (old.state == State::Sleeping) {
			old.frame = frame;

		} else if (old.state != State::Finished) {
			panic("Invalid outgoing thread state");
		}

        for (ThreadId step = 1;
             step <= MAX_THREADS;
             ++step) {

            const ThreadId id =
                (current + step) % MAX_THREADS;

            auto& next = threads[id];

            if (next.state != State::Runnable) {
                continue;
            }

            auto* resume = next.frame;

            if (!resume) {
                panic(
                    "Runnable thread has no saved frame"
                );
            }

            next.frame = nullptr;
            next.state = State::Running;

			current = id;

			ticks_left = QUANTUM_TICKS;

			return resume;
        }

        panic("No runnable kernel thread");
    }

	static bool wake_sleepers() {
		bool have_time = false;
		bool woke = false;

		uint64_t now = 0;

		for (ThreadId id = 1;
			id < MAX_THREADS;
			++id) {

			auto& thread = threads[id];

			if (thread.state != State::Sleeping) {
				continue;
			}

			if (!have_time) {
				now = kernel::time::monotonic_ns();

				if (!kernel::time::healthy()) {
					panic(
						"Clocksource failed while "
						"threads sleeping"
					);
				}

				have_time = true;
			}

			if (now < thread.wake_deadline_ns) {
				continue;
			}

			if (!thread.frame) {
				panic(
					"Sleeping thread has no saved frame"
				);
			}

			thread.wake_deadline_ns = 0;

			thread.state = State::Runnable;

			woke = true;

			__atomic_add_fetch(
				&wakeups,
				1,
				__ATOMIC_RELAXED
			);
		}

		return woke;
	}

	static bool request_sleep(
		uint64_t value,
		bool relative
	) {
		x86_64::InterruptGuard guard;

		if (!ready ||
			!preemption_enabled ||
			!guard.was_enabled() ||
			current == 0 ||
			threads[current].state != State::Running) {

			return false;
		}

		const uint64_t now =
			kernel::time::monotonic_ns();

		if (!kernel::time::healthy()) {
			return false;
		}

		if (relative &&
			value > UINT64_MAX - now) {

			return false;
		}

		const uint64_t deadline =
			relative ? now + value : value;

		if (deadline <= now) {
			return true;
		}

		const ThreadId id = current;

		auto& thread = threads[id];

		thread.wake_deadline_ns = deadline;

		thread.state = State::Sleeping;

		yield();

		// Execution resumes here after the scheduler
		// has woken and rescheduled this thread.

		if (current != id ||
			thread.state != State::Running ||
			thread.wake_deadline_ns != 0) {

			panic(
				"Sleeping thread resumed incorrectly"
			);
		}

		return true;
	}

	bool sleep_until(uint64_t deadline_ns) {
		return request_sleep(
			deadline_ns,
			false
		);
	}

	bool sleep_for_ns(uint64_t duration_ns) {
		return request_sleep(
			duration_ns,
			true
		);
	}

	uint64_t wake_count() {
		return __atomic_load_n(
			&wakeups,
			__ATOMIC_RELAXED
		);
	}

	static ExceptionFrame* timer_resume(
		ExceptionFrame* frame
	) {
		if (!preemption_enabled) {
			return frame;
		}

		const bool woke = wake_sleepers();

		if (--ticks_left != 0 &&
			!(woke && current == 0)) {

			return frame;
		}

		const ThreadId previous = current;

		auto* next = select_next(frame);

		if (previous != current) {
			__atomic_add_fetch(
				&timer_switches,
				1,
				__ATOMIC_RELAXED
			);
		}

		return next;
	}

	bool enable_preemption() {
		x86_64::InterruptGuard guard;

		if (!ready || preemption_enabled) {
			return false;
		}

		if (!x86_64::interrupts::attach_resume_selector(
				x86_64::vectors::LAPIC_TIMER,
				timer_resume
			)) {

			return false;
		}

		ticks_left = QUANTUM_TICKS;

		preemption_enabled = true;

		return true;
	}

	bool reap(ThreadId id) {
		x86_64::InterruptGuard guard;

		if (!ready ||
			current != 0 ||
			id == 0 ||
			id >= MAX_THREADS ||
			threads[id].state != State::Finished) {

			return false;
		}

		threads[id] = {};

		return true;
	}

	uint64_t timer_switch_count() {
		return __atomic_load_n(
			&timer_switches,
			__ATOMIC_RELAXED
		);
	}

    [[noreturn]]
    static void thread_entry() {

        if (current == 0 ||
            threads[current].state != State::Running) {
            panic("Invalid thread entry");
        }

        const auto base =
            reinterpret_cast<uintptr_t>(
                stacks[current - 1]
            );

        const auto rsp = x86_64::read_rsp();

        if (rsp < base ||
            rsp >= base + STACK_BYTES) {
            panic("Thread running on wrong stack");
        }

        // Execute the thread's supplied function.
        threads[current].entry();

        // Returning from the function terminates
        // the thread.
        asm volatile("cli" ::: "memory", "cc");

        threads[current].state = State::Finished;

        yield();

        panic("Finished thread resumed");
    }

    bool initialise() {
        if (ready) {
            return false;
        }

        if (!x86_64::interrupts::install(
                x86_64::vectors::SCHED_YIELD,
                yield_interrupt,
                {},
                select_next
            )) {
            return false;
        }

        threads[0].state = State::Running;

        ready = true;

        return true;
    }
    ThreadId create(Entry entry) {
		x86_64::InterruptGuard guard;
        if (!ready || !entry || current != 0) {
            return INVALID_THREAD;
        }

        for (ThreadId id = 1;
             id < MAX_THREADS;
             ++id) {

            if (threads[id].state != State::Empty) {
                continue;
            }

            const uintptr_t top =
                reinterpret_cast<uintptr_t>(
                    stacks[id - 1]
                ) + STACK_BYTES;

            // System V AMD64 function entry requires
            // the stack pointer to be 8 modulo 16.
            const uintptr_t rsp = top - 8;

            *reinterpret_cast<uint64_t*>(rsp) = 0;

            auto* frame = new (
                reinterpret_cast<void*>(
                    rsp - sizeof(ExceptionFrame)
                )
            ) ExceptionFrame {};

            frame->vector = x86_64::vectors::SCHED_YIELD;

            frame->rip =
                reinterpret_cast<uint64_t>(
                    thread_entry
                );

            frame->cs =
                x86_64::gdt::KERNEL_CODE;

            frame->rflags = 0x202;

            frame->rsp = rsp;

            frame->ss =
                x86_64::gdt::KERNEL_DATA;

            threads[id] = {
				State::Runnable,
				entry,
				frame,
				0
			};

            return id;
        }

        return INVALID_THREAD;
    }
    void yield() {
        if (!ready) {
            panic("Scheduler not initialised");
        }

        asm volatile(
            "int %0"
            :
            : "i"(unsigned(x86_64::vectors::SCHED_YIELD))
            : "memory", "cc"
        );
    }

    bool finished(ThreadId id) {
		x86_64::InterruptGuard guard;
        return id < MAX_THREADS &&
            threads[id].state == State::Finished;
    }

    ThreadId current_id() {
        return current;
    }

}