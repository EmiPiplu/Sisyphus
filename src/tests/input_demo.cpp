#include <kernel/input/input.hpp>
#include <kernel/input/layout.hpp>
#include <kernel/sched/scheduler.hpp>
#include <kernel/log/log.hpp>
#include "selftest.hpp"

namespace selftest {

    namespace in = kernel::input;
    namespace layout = kernel::input::layout;
    namespace sched = kernel::scheduler;

    static void input_demo_thread() {
        uint64_t last_dropped = 0;

        for (;;) {

            for (
                unsigned i = 0;
                i < 32;
                ++i
            ) {
                in::KeyEvent event {};

                if (!in::queue().try_pop(event)) {
                    break;
                }

                const auto translated =
                    layout::translate_uk(event);

                if (translated.kind ==
                    layout::Kind::Text) {

                    const unsigned cp =
                        unsigned(translated.codepoint);

                    if (cp >= 0x20 && cp <= 0x7E) {
                        kernel::KLog(
                            kernel::LogLevel::Info,
                            "Input %u: '%c' U+%04x",
                            unsigned(event.device),
                            int(cp),
                            cp
                        );

                    } else {
                        kernel::KLog(
                            kernel::LogLevel::Info,
                            "Input %u: U+%04x",
                            unsigned(event.device),
                            cp
                        );
                    }

                } else if (
                    translated.kind ==
                    layout::Kind::Special
                ) {
                    kernel::KLog(
                        kernel::LogLevel::Info,
                        "Input %u: special key %02x (mod=%02x)",
                        unsigned(event.device),
                        unsigned(translated.key),
                        unsigned(event.modifiers)
                    );
                }
            }

            const auto stats =
                in::queue().statistics();

            if (stats.dropped != last_dropped) {
                last_dropped = stats.dropped;

                kernel::KLog(
                    kernel::LogLevel::Warn,
                    "Input queue: %llu events dropped",
                    static_cast<unsigned long long>(
                        last_dropped
                    )
                );
            }

            if (!sched::sleep_for_ns(
                    10'000'000
                )) {

                kernel::KLog(
                    kernel::LogLevel::Warn,
                    "Input demo stopped"
                );

                return;
            }
        }
    }

    bool start_input_demo() {
        return sched::create(input_demo_thread) !=
            sched::INVALID_THREAD;
    }

}