#include <config.hpp>

#include <arch/x86_64/cpu/percpu.hpp>
#include <arch/x86_64/interrupts/interrupt_guard.hpp>
#include <arch/x86_64/interrupts/ipi.hpp>
#include <arch/x86_64/smp/smp.hpp>

#include <drivers/timers/hpet.hpp>
#include <drivers/video/framebuffer.hpp>

#include <graphics/console.hpp>
#include <graphics/font.hpp>

#include <kernel/log/log.hpp>
#include <kernel/panic/panic.hpp>
#include <kernel/sched/scheduler.hpp>

#include <lib/printf.hpp>

namespace selftest {

    namespace sched = kernel::scheduler;
    namespace smp = x86_64::smp;
    namespace hpet = x86_64::hpet;
    namespace font = graphics::font;

    static constexpr unsigned WORKERS = 5;

    static constexpr unsigned LABEL_CHARS = 16;

    static_assert(
        WORKERS <= sched::MAX_KERNEL_THREADS
    );

    static_assert(
        config::FRAMEBUFFER_HAMMER_BASE_MS > 0 &&
        config::FRAMEBUFFER_HAMMER_BASE_MS <= 5000
    );

    static constexpr graphics::Color COLORS[WORKERS] {
        {  0, 213, 255 },
        {255, 150, 246 },
        {255, 255, 255 },
        {255, 150, 246 },
        {  0, 213, 255 }
    };

    static constexpr graphics::Color WHITE {
        255, 255, 255
    };

    static constexpr graphics::Color CENTER_OFF {
        180, 180, 180
    };

    static constexpr graphics::Color BACKGROUND {
        23, 29, 39
    };

    struct Stripe {
        uint32_t x;
        uint32_t y;

        uint32_t width;
        uint32_t height;

        uint32_t cpu;

        uint64_t delay_ticks;

        uint32_t label_x;
        uint32_t label_y;

        bool label;
    };

    static Stripe stripes[WORKERS] {};

    static bool running = false;

    static void digits(
        char* destination,
        unsigned count,
        uint64_t value
    ) {
        while (count) {
            destination[--count] =
                char('0' + value % 10);

            value /= 10;
        }
    }

    static void draw_label(
        const Stripe& stripe,
        uint64_t flips
    ) {
        if (!stripe.label) {
            return;
        }

        char text[] = "CPU 0000 #000000";

        static_assert(
            sizeof(text) == LABEL_CHARS + 1
        );

        digits(
            text + 4,
            4,
            stripe.cpu
        );

        digits(
            text + 10,
            6,
            flips
        );

        font::draw_text(
            stripe.label_x,
            stripe.label_y,
            text,
            WHITE,
            BACKGROUND
        );
    }

    static void busy_delay(uint64_t ticks) {
        const uint64_t start =
            hpet::counter();

        do {
            // Reduce unnecessary HPET MMIO reads.
            //
            // PAUSE does not surrender the thread
            // to the scheduler.

            for (unsigned i = 0;
                 i < 1024;
                 ++i) {

                asm volatile(
                    "pause" ::: "memory"
                );
            }

        } while (
            hpet::elapsed(
                start,
                hpet::counter()
            ) < ticks
        );
    }

    [[noreturn]]
    static void worker(unsigned index) {

        // Wait until every worker has been created
        // and the framebuffer is ready.

        while (!__atomic_load_n(
                   &running,
                   __ATOMIC_ACQUIRE
               )) {

            asm volatile(
                "pause" ::: "memory"
            );
        }

        const auto& stripe =
            stripes[index];

        if (x86_64::percpu::current()->index !=
                stripe.cpu ||
            !sched::local_preemption_enabled()) {

            kernel::panic(
                "Invalid framebuffer hammer worker context"
            );
        }

        bool colored = true;

        uint64_t flips = 0;

        for (;;) {
            const graphics::Color color =
                colored
                    ? COLORS[index]
                    : (index == 2
                        ? CENTER_OFF
                        : WHITE);

            graphics::fill_rect(
                stripe.x,
                stripe.y,
                stripe.width,
                stripe.height,
                color
            );

            // Order framebuffer stores before
            // reporting this completed paint.

            asm volatile(
                "sfence" ::: "memory"
            );

            draw_label(
                stripe,
                ++flips
            );

            asm volatile(
                "sfence" ::: "memory"
            );

            colored = !colored;

            busy_delay(stripe.delay_ticks);
        }
    }

    static void Proc1() {
        worker(0);
    }

    static void Proc2() {
        worker(1);
    }

    static void Proc3() {
        worker(2);
    }

    static void Proc4() {
        worker(3);
    }

    static void Proc5() {
        worker(4);
    }

    void framebuffer_hammer() {
        x86_64::InterruptGuard irq;

        if (__atomic_load_n(
                &running,
                __ATOMIC_ACQUIRE
            )) {

            return;
        }

        const uint32_t total =
            smp::count();

        if (!graphics::available() ||
            !hpet::available() ||
            !hpet::information().period_fs ||
            total < 2 ||
            !x86_64::ipi::ready() ||
            !sched::local_preemption_enabled()) {

            kernel::KLog(
                kernel::LogLevel::Warn,
                "Framebuffer hammer unavailable"
            );

            return;
        }

        const uint32_t w =
            graphics::width();

        const uint32_t h =
            graphics::height();

        const uint32_t top =
            graphics::console::available()
                ? graphics::console::top_inset()
                : 0;

        if (w < WORKERS ||
            h <= top) {

            kernel::KLog(
                kernel::LogLevel::Warn,
                "Framebuffer hammer: display too small"
            );

            return;
        }

        constexpr bool shared =
            config::FRAMEBUFFER_HAMMER ==
                config::FramebufferHammerMode::Shared;

        const uint32_t requested =
            shared ? 2u : WORKERS;

        const uint32_t cpu_count =
            total < requested
                ? total
                : requested;

        // Leave the BSP alone if enough APs
        // are available.

        const uint32_t first_cpu =
            total > cpu_count
                ? 1u
                : 0u;

        const uint64_t label_width =
            uint64_t(font::width()) * LABEL_CHARS;

        const bool labels =
            font::available() &&
            label_width != 0 &&
            label_width <= w / WORKERS &&
            uint64_t(h - top) >
                uint64_t(font::height()) + 8;

        const uint32_t footer =
            labels
                ? font::height() + 8
                : 0;

        const uint32_t paint_height =
            h - top - footer;

        const auto& hp =
            hpet::information();

        // Prepare every stripe before creating
        // any of the worker threads.

        for (unsigned i = 0;
             i < WORKERS;
             ++i) {

            auto& stripe =
                stripes[i];

            stripe.x =
                uint32_t(
                    uint64_t(w) * i / WORKERS
                );

            const uint32_t right =
                uint32_t(
                    uint64_t(w) * (i + 1)
                    / WORKERS
                );

            stripe.y = top;

            stripe.width =
                right - stripe.x;

            stripe.height =
                paint_height;

            stripe.cpu =
                first_cpu + i % cpu_count;

            // Stagger the painting intervals so
            // the workers don't flash in sync.

            const uint64_t delay_ms =
                config::FRAMEBUFFER_HAMMER_BASE_MS +
                uint64_t(i) * 60;

            stripe.delay_ticks =
                (delay_ms * 1'000'000'000'000ull
                 + hp.period_fs - 1)
                / hp.period_fs;

            if (!hp.counter_64bit &&
                stripe.delay_ticks > UINT32_MAX / 2u) {

                kernel::KLog(
                    kernel::LogLevel::Warn,
                    "Framebuffer hammer delay exceeds HPET range"
                );

                return;
            }

            stripe.label = labels;

            if (labels) {
                stripe.label_x =
                    stripe.x +
                    (stripe.width -
                     uint32_t(label_width)) / 2;

                stripe.label_y =
                    top + paint_height + 4;
            }
        }

        static constexpr sched::Entry entries[WORKERS] {
            Proc1,
            Proc2,
            Proc3,
            Proc4,
            Proc5
        };

        kernel::KLog(
            kernel::LogLevel::Info,
            "Framebuffer hammer: %u workers "
            "on %u CPUs (%s)",
            WORKERS,
            cpu_count,
            shared ? "shared" : "parallel"
        );

        for (unsigned i = 0;
             i < WORKERS;
             ++i) {

            const auto id =
                sched::create_on(
                    stripes[i].cpu,
                    entries[i]
                );

            if (id == sched::INVALID_THREAD) {
                kernel::panic(
                    "Failed to create framebuffer hammer worker"
                );
            }

            kernel::KLog(
                kernel::LogLevel::Ok,
                "Hammer %u: thread %u on CPU %u",
                i + 1,
                id,
                stripes[i].cpu
            );
        }

        // The demo now owns the area below
        // the status bar.

        kernel::output::set_framebuffer_output(
            false
        );

        graphics::fill_rect(
            0,
            top,
            w,
            h - top,
            BACKGROUND
        );

        for (unsigned i = 0;
             i < WORKERS;
             ++i) {

            draw_label(
                stripes[i],
                0
            );
        }

        asm volatile(
            "sfence" ::: "memory"
        );

        // UNLEASH THE CHAOS.

        __atomic_store_n(
            &running,
            true,
            __ATOMIC_RELEASE
        );

        kernel::KLog(
            kernel::LogLevel::Ok,
            "Framebuffer hammer running; "
            "console redirected to serial"
        );
    }

}