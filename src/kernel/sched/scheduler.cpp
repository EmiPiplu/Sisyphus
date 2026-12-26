#include "scheduler.hpp"

#include <arch/x86_64/interrupts/vectors.hpp>
#include <arch/x86_64/exceptions/exception_frame.hpp>
#include <arch/x86_64/cpu/gdt.hpp>
#include <arch/x86_64/cpu/percpu.hpp>
#include <arch/x86_64/cpu/registers.hpp>
#include <arch/x86_64/smp/smp.hpp>
#include <arch/x86_64/interrupts/apic.hpp>
#include <arch/x86_64/interrupts/ipi.hpp>
#include <arch/x86_64/interrupts/interrupts.hpp>
#include <arch/x86_64/interrupts/interrupt_guard.hpp>
#include <memory/heap.hpp>
#include <kernel/sync/spinlock.hpp>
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

    namespace apic = x86_64::apic;
    namespace smp = x86_64::smp;
    namespace vectors = x86_64::vectors;

    static constexpr uint32_t QUANTUM_TICKS = 4;
	static constexpr ThreadId MAX_THREADS =
		MAX_KERNEL_THREADS + 1;

	static constexpr size_t STACK_BYTES =
		KERNEL_STACK_BYTES;

	static constexpr size_t STARTUP_STACK_RESERVE =
	    3 * (STACK_BYTES + 64);

	static bool timer_selector_ready = false;

    enum class State : uint32_t {
        Empty,
        Runnable,
        Running,
        Sleeping,
        Finishing,
        Finished
    };

    struct Thread {
        uint32_t state = 0;
        uint32_t owner = 0;

        Entry entry = nullptr;
        ExceptionFrame* frame = nullptr;

        uint64_t wake_deadline_ns = 0;
    };

    struct alignas(64) CpuState {
        Thread idle {};

        uint64_t timer_switches = 0;
        uint64_t wakeups = 0;

        ThreadId current = 0;
        ThreadId retiring = 0;

        uint32_t ticks_left = 0;

        bool ready = false;
        bool preemption_enabled = false;
    };

    static_assert(sizeof(CpuState) == 64);

    static constinit CpuState cpu_states[
        smp::MAX_PROCESSORS
    ] {};

    static constinit sync::SpinLock scheduler_lock {};

    static Thread threads[MAX_THREADS - 1] {};

    static void* stacks[MAX_THREADS - 1] {};

    static uint32_t local_index() {
        const uint32_t index =
            x86_64::percpu::current()->index;

        if (index >= smp::MAX_PROCESSORS) {
            panic("Invalid scheduler CPU index");
        }

        return index;
    }

    static CpuState& local_state() {
        return cpu_states[local_index()];
    }

    static Thread& thread_at(
        CpuState& cpu,
        ThreadId id
    ) {
        if (id >= MAX_THREADS) {
            panic("Invalid scheduler thread ID");
        }

        return id == 0
            ? cpu.idle
            : threads[id - 1];
    }

    static State state_of(
        const Thread& thread
    ) {
        return static_cast<State>(
            __atomic_load_n(
                &thread.state,
                __ATOMIC_ACQUIRE
            )
        );
    }

    static void set_state(
        Thread& thread,
        State state
    ) {
        __atomic_store_n(
            &thread.state,
            static_cast<uint32_t>(state),
            __ATOMIC_RELEASE
        );
    }

    // Called on the owner CPU, with the scheduler locked.
    // Execution must have reached a different stack.
    static void finish_retired_locked(
        CpuState& cpu,
        uint32_t index
    ) {
        if (!cpu.retiring) {
            return;
        }

        const ThreadId id = cpu.retiring;

        if (id == cpu.current) {
            panic("Retiring thread still owns the CPU");
        }

        auto& thread = thread_at(cpu, id);

        if (thread.owner != index ||
            state_of(thread) != State::Finishing) {

            panic("Invalid retiring thread");
        }

        cpu.retiring = 0;

        set_state(thread, State::Finished);
    }

    static void register_local_locked(
        CpuState& cpu,
        uint32_t index
    ) {
        cpu.idle.owner = index;

        set_state(cpu.idle, State::Running);

        cpu.current = 0;
        cpu.ticks_left = QUANTUM_TICKS;
        cpu.ready = true;
    }

    static void yield_interrupt(
        const ExceptionFrame&
    ) {}

    // The wakeup IPI only wakes the AP.
    // Its idle loop decides whether to schedule.
    static bool wake_begin(uint8_t vector) {
        return vector == vectors::IPI_RESCHEDULE &&
            apic::in_service(vector);
    }

    static void wake_interrupt(
        const ExceptionFrame&
    ) {}

    static void wake_end(uint8_t vector) {
        if (!apic::end_of_interrupt() ||
            apic::in_service(vector)) {

            panic("Scheduler wake IPI EOI failed");
        }
    }

    static ExceptionFrame* select_next_locked(
        CpuState& cpu,
        uint32_t index,
        ExceptionFrame* frame
    ) {
        if (!cpu.ready) {
            panic("Scheduling on an unregistered CPU");
        }

        finish_retired_locked(cpu, index);

        auto& old = thread_at(cpu, cpu.current);

        if (old.owner != index) {
            panic("Outgoing thread has wrong CPU owner");
        }

        switch (state_of(old)) {
            case State::Running:
                old.frame = frame;
                set_state(old, State::Runnable);
                break;

            case State::Sleeping:
                old.frame = frame;
                break;

            case State::Finishing:
                if (!cpu.current) {
                    panic("Idle context cannot terminate");
                }

                cpu.retiring = cpu.current;
                break;

            default:
                panic("Invalid outgoing thread state");
        }

        for (ThreadId step = 1;
             step <= MAX_THREADS;
             ++step) {

            const ThreadId id =
                (cpu.current + step) % MAX_THREADS;

            auto& next = thread_at(cpu, id);

            if (state_of(next) != State::Runnable ||
                next.owner != index) {

                continue;
            }

            auto* resume = next.frame;

            if (!resume) {
                panic("Runnable thread has no saved frame");
            }

            next.frame = nullptr;

            set_state(next, State::Running);

            cpu.current = id;
            cpu.ticks_left = QUANTUM_TICKS;

            return resume;
        }

        panic("No runnable kernel thread");
    }

    static ExceptionFrame* select_next(
        ExceptionFrame* frame
    ) {
        sync::IrqSpinGuard guard(scheduler_lock);

        return select_next_locked(
            local_state(),
            local_index(),
            frame
        );
    }

    static bool wake_sleepers_locked(
        CpuState& cpu,
        uint32_t index
    ) {
        bool have_time = false;
        bool woke = false;

        uint64_t now = 0;

        for (ThreadId id = 1;
             id < MAX_THREADS;
             ++id) {

            auto& thread = thread_at(cpu, id);

            if (state_of(thread) != State::Sleeping ||
                thread.owner != index) {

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
                panic("Sleeping thread has no saved frame");
            }

            thread.wake_deadline_ns = 0;

            set_state(thread, State::Runnable);

            woke = true;

            __atomic_add_fetch(
                &cpu.wakeups,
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
        x86_64::InterruptGuard irq;
        auto& cpu = local_state();

        if (!cpu.ready ||
            !cpu.preemption_enabled ||
            !irq.was_enabled() ||
            cpu.current == 0) {

            return false;
        }

        const ThreadId id = cpu.current;
        const uint32_t index = local_index();

        const uint64_t now =
            kernel::time::monotonic_ns();

        if (!kernel::time::healthy() ||
            (relative && value > UINT64_MAX - now)) {

            return false;
        }

        const uint64_t deadline =
            relative ? now + value : value;

        {
            sync::IrqSpinGuard guard(scheduler_lock);

            auto& thread = thread_at(cpu, id);

            if (thread.owner != index ||
                state_of(thread) != State::Running) {

                return false;
            }

            if (deadline <= now) {
                return true;
            }

            thread.wake_deadline_ns = deadline;

            set_state(thread, State::Sleeping);
        }

        // Never hold the scheduler lock across a switch.
        yield();

        {
            sync::IrqSpinGuard guard(scheduler_lock);

            const auto& thread = thread_at(cpu, id);

            if (cpu.current != id ||
                thread.owner != index ||
                state_of(thread) != State::Running ||
                thread.wake_deadline_ns != 0) {

                panic("Sleeping thread resumed incorrectly");
            }
        }

        return true;
    }

    bool sleep_until(uint64_t deadline_ns) {
        return request_sleep(deadline_ns, false);
    }

    bool sleep_for_ns(uint64_t duration_ns) {
        return request_sleep(duration_ns, true);
    }

    uint64_t wake_count() {
        return __atomic_load_n(
            &local_state().wakeups,
            __ATOMIC_RELAXED
        );
    }

    static ExceptionFrame* timer_resume(
        ExceptionFrame* frame
    ) {
        auto& cpu = local_state();

        if (!cpu.ready || !cpu.preemption_enabled) {
            return frame;
        }

        sync::IrqSpinGuard guard(scheduler_lock);

        const uint32_t index = local_index();

        const bool woke =
            wake_sleepers_locked(cpu, index);

        if (--cpu.ticks_left != 0 &&
            !(woke && cpu.current == 0)) {

            return frame;
        }

        const ThreadId previous = cpu.current;

        auto* next = select_next_locked(
            cpu,
            index,
            frame
        );

        if (previous != cpu.current) {
            __atomic_add_fetch(
                &cpu.timer_switches,
                1,
                __ATOMIC_RELAXED
            );
        }

        return next;
    }

    bool enable_preemption() {
		x86_64::InterruptGuard irq;

		auto& cpu = local_state();

		if (!cpu.ready ||
			cpu.preemption_enabled ||
			local_index() != 0) {

			return false;
		}

		if (!x86_64::interrupts::attach_resume_selector(
				vectors::LAPIC_TIMER,
				timer_resume
			)) {

			return false;
		}

		cpu.ticks_left = QUANTUM_TICKS;
		cpu.preemption_enabled = true;

		__atomic_store_n(
			&timer_selector_ready,
			true,
			__ATOMIC_RELEASE
		);

		return true;
	}

	bool enable_ap_preemption() {
		x86_64::InterruptGuard irq;

		auto& cpu = local_state();

		if (local_index() == 0 ||
			!cpu.ready ||
			cpu.preemption_enabled ||
			!__atomic_load_n(
				&timer_selector_ready,
				__ATOMIC_ACQUIRE
			)) {

			return false;
		}

		cpu.ticks_left = QUANTUM_TICKS;
		cpu.preemption_enabled = true;

		return true;
	}

	bool local_preemption_enabled() {
		x86_64::InterruptGuard irq;

		return local_state().preemption_enabled;
	}

	uint64_t timer_switch_count_on(
		uint32_t index
	) {
		if (index >= smp::MAX_PROCESSORS) {
			panic("Invalid CPU scheduler index");
		}

		return __atomic_load_n(
			&cpu_states[index].timer_switches,
			__ATOMIC_RELAXED
		);
	}

    uint64_t timer_switch_count() {
        return __atomic_load_n(
            &local_state().timer_switches,
            __ATOMIC_RELAXED
        );
    }

    [[noreturn]]
    static void thread_entry() {
        auto& cpu = local_state();

        const ThreadId id = cpu.current;
        const uint32_t index = local_index();

        if (!cpu.ready ||
            !id ||
            id >= MAX_THREADS) {

            panic("Invalid thread entry");
        }

        Entry entry;

        {
            sync::IrqSpinGuard guard(scheduler_lock);

            const auto& thread = thread_at(cpu, id);

            if (state_of(thread) != State::Running ||
                thread.owner != index ||
                !thread.entry) {

                panic("Invalid thread entry state");
            }

            entry = thread.entry;
        }

        const auto base =
            reinterpret_cast<uintptr_t>(
                stacks[id - 1]
            );

		if (!base) {
			panic("Running thread has no allocated stack");
		}

        const auto rsp = x86_64::read_rsp();

        if (rsp < base ||
            rsp >= base + STACK_BYTES) {

            panic("Thread running on wrong stack");
        }

        entry();

        asm volatile("cli" ::: "memory", "cc");

        {
            sync::IrqSpinGuard guard(scheduler_lock);

            auto& thread = thread_at(cpu, id);

            if (cpu.current != id ||
                thread.owner != index ||
                state_of(thread) != State::Running) {

                panic("Invalid terminating thread state");
            }

            set_state(thread, State::Finishing);
        }

        yield();

        panic("Finished thread resumed");
    }

    bool initialise() {

		if (local_index() != 0 ||
			!::memory::heap::reserve_available(
				STARTUP_STACK_RESERVE
			)) {

			return false;
		}

        sync::IrqSpinGuard guard(scheduler_lock);

        auto& cpu = local_state();

        if (local_index() != 0 || cpu.ready) {
            return false;
        }

        if (!x86_64::interrupts::install(
                vectors::SCHED_YIELD,
                yield_interrupt,
                {},
                select_next
            )) {

            return false;
        }

        if (!x86_64::interrupts::install(
                vectors::IPI_RESCHEDULE,
                wake_interrupt,
                {
                    wake_begin,
                    wake_end
                }
            )) {

            x86_64::interrupts::remove(
                vectors::SCHED_YIELD
            );

            return false;
        }

        register_local_locked(cpu, 0);

        return true;
    }

    bool register_ap() {
        sync::IrqSpinGuard guard(scheduler_lock);

        const uint32_t index = local_index();
        auto& cpu = local_state();

        if (!index ||
            index >= smp::count() ||
            !cpu_states[0].ready ||
            cpu.ready) {

            return false;
        }

        register_local_locked(cpu, index);

        return true;
    }

    bool ap_idle_work() {
        x86_64::InterruptGuard irq;

        sync::IrqSpinGuard guard(scheduler_lock);

        const uint32_t index = local_index();
        auto& cpu = local_state();

        if (!index ||
            !cpu.ready ||
            cpu.current != 0 ||
            irq.was_enabled()) {

            panic("Invalid AP scheduler idle context");
        }

        finish_retired_locked(cpu, index);

        for (ThreadId id = 1;
             id < MAX_THREADS;
             ++id) {

            const auto& thread = thread_at(cpu, id);

            if (thread.owner == index &&
                state_of(thread) == State::Runnable) {

                return true;
            }
        }

        return false;
    }

    ThreadId create_on(
		uint32_t cpu_index,
		Entry entry
	) {
		x86_64::InterruptGuard irq;

		auto& bsp = local_state();

		if (local_index() != 0 ||
			!bsp.ready ||
			bsp.current != 0 ||
			!entry ||
			cpu_index >= smp::MAX_PROCESSORS) {

			return INVALID_THREAD;
		}

		const smp::Processor* target = nullptr;

		if (cpu_index != 0) {
			target = smp::processor_at(cpu_index);

			if (!target ||
				!x86_64::ipi::ready() ||
				smp::ap_stage(cpu_index) !=
					smp::ApStage::Parked) {

				return INVALID_THREAD;
			}
		}

		ThreadId id = INVALID_THREAD;

		// Find an available thread slot.

		{
			sync::IrqSpinGuard guard(scheduler_lock);

			if (!cpu_states[cpu_index].ready) {
				return INVALID_THREAD;
			}

			finish_retired_locked(bsp, 0);

			for (ThreadId candidate = 1;
				candidate < MAX_THREADS;
				++candidate) {

				if (state_of(
						threads[candidate - 1]
					) != State::Empty) {

					continue;
				}

				if (stacks[candidate - 1]) {
					panic(
						"Empty thread slot still owns a stack"
					);
				}

				id = candidate;

				break;
			}
		}

		if (id == INVALID_THREAD) {
			return INVALID_THREAD;
		}

		// Allocate without holding scheduler_lock.

		void* stack =
			::memory::heap::allocate(STACK_BYTES);

		if (!stack) {
			return INVALID_THREAD;
		}

		const auto base =
			reinterpret_cast<uintptr_t>(stack);

		if (base & 15u) {
			panic("Misaligned kernel thread stack");
		}

		const uintptr_t top =
			base + STACK_BYTES;

		const uintptr_t rsp = top - 8;

		*reinterpret_cast<uint64_t*>(rsp) = 0;

		auto* frame = new (
			reinterpret_cast<void*>(
				rsp - sizeof(ExceptionFrame)
			)
		) ExceptionFrame {};

		frame->vector =
			vectors::SCHED_YIELD;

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

		// Publish the completed thread.

		{
			sync::IrqSpinGuard guard(scheduler_lock);

			auto& thread = threads[id - 1];

			if (state_of(thread) != State::Empty ||
				stacks[id - 1]) {

				panic(
					"Thread slot changed during allocation"
				);
			}

			stacks[id - 1] = stack;

			thread.owner = cpu_index;
			thread.entry = entry;
			thread.frame = frame;
			thread.wake_deadline_ns = 0;

			set_state(thread, State::Runnable);
		}

		// Wake the remote scheduler if necessary.

		if (target) {
			if (const char* error =
					apic::send_fixed(
						target->apic_id,
						vectors::IPI_RESCHEDULE
					)) {

				panic(error);
			}
		}

		return id;
	}

    ThreadId create(Entry entry) {
        return create_on(0, entry);
    }

    void yield() {
        if (!local_state().ready) {
            panic("Scheduler not initialised on this CPU");
        }

        asm volatile(
            "int %0"
            :
            : "i"(unsigned(vectors::SCHED_YIELD))
            : "memory", "cc"
        );
    }

    bool finished(ThreadId id) {
        x86_64::InterruptGuard irq;

        auto& cpu = local_state();

        if (!cpu.ready ||
            id == 0 ||
            id >= MAX_THREADS) {

            return false;
        }

        // A local terminating thread may have returned
        // us to this stack through a yield or timer.
        if (cpu.retiring) {
            sync::IrqSpinGuard guard(scheduler_lock);

            finish_retired_locked(
                cpu,
                local_index()
            );
        }

        // Do not acquire the scheduler lock merely to
        // poll a remote worker's completion.
        return state_of(threads[id - 1]) ==
            State::Finished;
    }

    bool reap(ThreadId id) {
		x86_64::InterruptGuard irq;

		auto& bsp = local_state();

		if (local_index() != 0 ||
			!bsp.ready ||
			bsp.current != 0 ||
			id == 0 ||
			id >= MAX_THREADS) {

			return false;
		}

		void* stack = nullptr;

		{
			sync::IrqSpinGuard guard(scheduler_lock);

			finish_retired_locked(bsp, 0);

			auto& thread = threads[id - 1];

			if (state_of(thread) != State::Finished) {
				return false;
			}

			stack = stacks[id - 1];

			if (!stack) {
				panic(
					"Finished thread has no allocated stack"
				);
			}

			stacks[id - 1] = nullptr;

			thread.owner = 0;
			thread.entry = nullptr;
			thread.frame = nullptr;
			thread.wake_deadline_ns = 0;

			set_state(thread, State::Empty);
		}

		// The thread has retired from its stack.
		// Release memory outside scheduler_lock.

		if (!::memory::heap::release(stack)) {
			panic(
				"Failed to release kernel thread stack"
			);
		}

		return true;
	}

    ThreadId current_id() {
        const auto& cpu = local_state();

        return cpu.ready
            ? cpu.current
            : INVALID_THREAD;
    }

}