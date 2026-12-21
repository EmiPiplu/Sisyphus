#include "scheduler.hpp"

#include "../arch/x86_64/exception_frame.hpp"
#include "../arch/x86_64/gdt.hpp"
#include "../arch/x86_64/interrupts.hpp"
#include "../arch/x86_64/registers.hpp"

#include "../panic.hpp"

#include <stddef.h>

inline void* operator new(
    size_t,
    void* address
) noexcept {
    return address;
}

namespace kernel::scheduler {

    using x86_64::ExceptionFrame;

    static constexpr uint8_t YIELD_VECTOR = 0xF1;

    static constexpr ThreadId MAX_THREADS = 4;

    static constexpr size_t STACK_BYTES =
        64 * 1024;

    enum class State {
        Empty,
        Runnable,
        Running,
        Finished
    };

    struct Thread {
        State state;

        Entry entry;

        ExceptionFrame* frame;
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

            return resume;
        }

        panic("No runnable kernel thread");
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
                YIELD_VECTOR,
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

            frame->vector = YIELD_VECTOR;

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
                frame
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
            "int $0xF1"
            ::: "memory", "cc"
        );
    }

    bool finished(ThreadId id) {
        return id < MAX_THREADS &&
            threads[id].state == State::Finished;
    }

    ThreadId current_id() {
        return current;
    }

}