#include <kernel/input/input.hpp>
#include <kernel/log/log.hpp>
#include <kernel/panic/panic.hpp>
#include <kernel/sched/scheduler.hpp>

#include <arch/x86_64/cpu/percpu.hpp>
#include <arch/x86_64/interrupts/ipi.hpp>
#include <arch/x86_64/paging/paging.hpp>
#include <arch/x86_64/smp/smp.hpp>

#include <drivers/timers/hpet.hpp>

namespace selftest {

    namespace in = kernel::input;
    namespace sched = kernel::scheduler;
    namespace smp = x86_64::smp;
    namespace hpet = x86_64::hpet;

    using in::Key;
    using in::KeyAction;
    using in::SubmitResult;

    static void require(
        bool condition,
        const char* message
    ) {
        if (!condition) {
            kernel::panic(message);
        }
    }

    static void submit(
        in::InputQueue& queue,
        in::DeviceId device,
        Key key,
        KeyAction action
    ) {
        require(
            queue.submit_key(
                device,
                key,
                action
            ) == SubmitResult::Queued,

            "Input submission failed"
        );
    }

    static void expect(
        in::InputQueue& queue,
        uint64_t sequence,
        in::DeviceId device,
        Key key,
        KeyAction action,
        in::Modifiers modifiers
    ) {
        in::KeyEvent event {};

        require(
            queue.try_pop(event) &&
            event.sequence == sequence &&
            event.device == device &&
            event.key == key &&
            event.action == action &&
            event.modifiers == modifiers,

            "Input event mismatch"
        );
    }

    static void basic() {
        // Isolated test queue:
        // no fake keys reach production.
        static in::InputQueue queue {};

        const auto a =
            queue.register_keyboard();

        const auto b =
            queue.register_keyboard();

        constexpr auto shift =
            in::modifier::LEFT_SHIFT;

        require(
            a != 0 &&
            b != 0 &&
            a != b,

            "Input registration failed"
        );

        require(
            queue.submit_key(
                0,
                Key::A,
                KeyAction::Press
            ) == SubmitResult::Invalid &&

            queue.submit_key(
                a,
                Key::Unknown,
                KeyAction::Press
            ) == SubmitResult::Invalid &&

            queue.submit_key(
                a,
                Key::A,
                KeyAction::Release
            ) == SubmitResult::Ignored,

            "Input validation failed"
        );

        submit(
            queue, a,
            Key::LeftShift, KeyAction::Press
        );

        submit(
            queue, b,
            Key::LeftShift, KeyAction::Press
        );

        submit(
            queue, a,
            Key::LeftShift, KeyAction::Release
        );

        require(
            !queue.key_down(a, Key::LeftShift) &&
            queue.key_down(b, Key::LeftShift) &&
            queue.statistics().modifiers == shift,

            "Shared modifier state failed"
        );

        submit(
            queue, a,
            Key::A, KeyAction::Press
        );

        require(
            queue.submit_key(
                a,
                Key::A,
                KeyAction::Press
            ) == SubmitResult::Ignored,

            "Duplicate key press was not ignored"
        );

        submit(
            queue, a,
            Key::A, KeyAction::Repeat
        );

        submit(
            queue, a,
            Key::A, KeyAction::Release
        );

        submit(
            queue, b,
            Key::LeftShift, KeyAction::Release
        );

        expect(
            queue, 1, a,
            Key::LeftShift,
            KeyAction::Press,
            shift
        );

        expect(
            queue, 2, b,
            Key::LeftShift,
            KeyAction::Press,
            shift
        );

        expect(
            queue, 3, a,
            Key::LeftShift,
            KeyAction::Release,
            shift
        );

        expect(
            queue, 4, a,
            Key::A,
            KeyAction::Press,
            shift
        );

        expect(
            queue, 5, a,
            Key::A,
            KeyAction::Repeat,
            shift
        );

        expect(
            queue, 6, a,
            Key::A,
            KeyAction::Release,
            shift
        );

        expect(
            queue, 7, b,
            Key::LeftShift,
            KeyAction::Release,
            0
        );

        require(
            queue.statistics().pending == 0 &&
            queue.statistics().modifiers == 0,

            "Input state did not return to idle"
        );

        // Fill the ring, crossing its physical end.

        for (size_t i = 0;
             i < in::QUEUE_CAPACITY;
             ++i) {

            submit(
                queue,
                a,
                Key::B,
                (i & 1)
                    ? KeyAction::Release
                    : KeyAction::Press
            );
        }

        require(
            queue.statistics().pending ==
                in::QUEUE_CAPACITY,

            "Input queue failed to fill"
        );

        // Dropped events must still update
        // physical state.

        require(
            queue.submit_key(
                a,
                Key::LeftShift,
                KeyAction::Press
            ) == SubmitResult::Dropped &&

            queue.key_down(a, Key::LeftShift) &&
            queue.statistics().modifiers == shift,

            "Input overflow lost key state"
        );

        require(
            queue.submit_key(
                a,
                Key::LeftShift,
                KeyAction::Release
            ) == SubmitResult::Dropped &&

            !queue.key_down(a, Key::LeftShift) &&
            queue.statistics().modifiers == 0,

            "Input overflow left a stuck modifier"
        );

        for (size_t i = 0;
             i < in::QUEUE_CAPACITY;
             ++i) {

            expect(
                queue,
                8 + i,
                a,
                Key::B,
                (i & 1)
                    ? KeyAction::Release
                    : KeyAction::Press,
                0
            );
        }

        // Two dropped events must appear
        // as a sequence gap.

        submit(
            queue, a,
            Key::C, KeyAction::Press
        );

        expect(
            queue,
            10 + in::QUEUE_CAPACITY,
            a,
            Key::C,
            KeyAction::Press,
            0
        );

        submit(
            queue, a,
            Key::C, KeyAction::Release
        );

        expect(
            queue,
            11 + in::QUEUE_CAPACITY,
            a,
            Key::C,
            KeyAction::Release,
            0
        );

        in::KeyEvent unused {};

        const auto stats =
            queue.statistics();

        require(
            !queue.try_pop(unused) &&
            stats.pending == 0 &&
            stats.dropped == 2 &&
            stats.generated ==
                11 + in::QUEUE_CAPACITY,

            "Input overflow accounting failed"
        );

        kernel::KLog(
            kernel::LogLevel::Ok,

            "Input queue self-test PASSED "
            "(FIFO, modifiers, overflow)"
        );
    }

    static in::InputQueue multicore_queue {};

    static in::DeviceId ap_device =
        in::INVALID_DEVICE;

    static uint32_t ap_ready = 0;
    static uint32_t start_producers = 0;

    static constexpr size_t PAIRS = 32;

    template<typename Predicate>
    static void wait_for(Predicate predicate) {
        const auto& hp =
            hpet::information();

        require(
            hpet::available() &&
            hp.period_fs,

            "Input SMP watchdog unavailable"
        );

        uint64_t timeout =
            (2'000'000'000'000'000ull +
             hp.period_fs - 1) /
            hp.period_fs;

        if (!hp.counter_64bit &&
            timeout > UINT32_MAX / 2u) {

            timeout = UINT32_MAX / 2u;
        }

        const auto start =
            hpet::counter();

        for (uint64_t polls = 0;
             polls < 320'000'000ull;
             ++polls) {

            if (predicate()) {
                return;
            }

            if ((polls & 63u) == 0 &&
                hpet::elapsed(
                    start,
                    hpet::counter()
                ) >= timeout) {

                break;
            }

            asm volatile(
                "pause" ::: "memory"
            );
        }

        kernel::panic(
            "Input SMP self-test timed out"
        );
    }

    static void produce(in::DeviceId device) {
        for (size_t i = 0;
             i < PAIRS;
             ++i) {

            submit(
                multicore_queue,
                device,
                Key::D,
                KeyAction::Press
            );

            submit(
                multicore_queue,
                device,
                Key::D,
                KeyAction::Release
            );
        }
    }

    static void ap_producer() {
        require(
            x86_64::percpu::current()->index == 1,

            "Input producer running on wrong CPU"
        );

        __atomic_store_n(
            &ap_ready,
            1u,
            __ATOMIC_RELEASE
        );

        wait_for([] {
            return __atomic_load_n(
                &start_producers,
                __ATOMIC_ACQUIRE
            ) != 0;
        });

        produce(ap_device);
    }

    static void multicore() {
        if (smp::count() < 2 ||
            !x86_64::ipi::ready() ||
            smp::ap_stage(1) != smp::ApStage::Parked ||
            !x86_64::paging::mutations_allowed()) {

            kernel::KLog(
                kernel::LogLevel::Warn,

                "Input SMP self-test skipped: "
                "AP unavailable"
            );

            return;
        }

        const auto bsp_device =
            multicore_queue.register_keyboard();

        ap_device =
            multicore_queue.register_keyboard();

        require(
            bsp_device != 0 &&
            ap_device != 0 &&
            bsp_device != ap_device,

            "Input SMP registration failed"
        );

        const auto thread =
            sched::create_on(
                1,
                ap_producer
            );

        require(
            thread != sched::INVALID_THREAD,

            "Input AP producer creation failed"
        );

        wait_for([] {
            return __atomic_load_n(
                &ap_ready,
                __ATOMIC_ACQUIRE
            ) != 0;
        });

        __atomic_store_n(
            &start_producers,
            1u,
            __ATOMIC_RELEASE
        );

        produce(bsp_device);

        wait_for([&] {
            return sched::finished(thread);
        });

        require(
            sched::reap(thread),

            "Input AP producer reaping failed"
        );

        size_t counts[2] {};

        in::KeyEvent event {};

        for (uint64_t sequence = 1;
             sequence <= PAIRS * 4;
             ++sequence) {

            require(
                multicore_queue.try_pop(event),

                "Input SMP queue missing event"
            );

            require(
                event.device == bsp_device ||
                event.device == ap_device,

                "Input SMP queue invalid device"
            );

            const size_t slot =
                event.device == bsp_device
                    ? 0
                    : 1;

            const auto expected =
                (counts[slot] & 1)
                    ? KeyAction::Release
                    : KeyAction::Press;

            require(
                event.sequence == sequence &&
                event.key == Key::D &&
                event.action == expected &&
                event.modifiers == 0,

                "Input SMP ordering corrupted"
            );

            ++counts[slot];
        }

        const auto stats =
            multicore_queue.statistics();

        require(
            counts[0] == PAIRS * 2 &&
            counts[1] == PAIRS * 2 &&
            stats.pending == 0 &&
            stats.dropped == 0 &&
            stats.generated == PAIRS * 4 &&

            !multicore_queue.key_down(
                bsp_device,
                Key::D
            ) &&

            !multicore_queue.key_down(
                ap_device,
                Key::D
            ),

            "Input SMP final state mismatch"
        );

        kernel::KLog(
            kernel::LogLevel::Ok,

            "Multicore input queue PASSED "
            "(%u events, 2 CPUs)",

            static_cast<unsigned>(PAIRS * 4)
        );
    }

    void input() {
        basic();
        multicore();
    }

}