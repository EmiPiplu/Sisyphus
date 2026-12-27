#include "keyboard.hpp"

#include <arch/x86_64/io.hpp>
#include <drivers/firmware/acpi/tables.hpp>
#include <drivers/timers/hpet.hpp>
#include <kernel/sched/scheduler.hpp>
#include <kernel/log/log.hpp>

namespace drivers::ps2 {

    namespace hpet = x86_64::hpet;
    namespace sched = kernel::scheduler;

    constexpr uint16_t DATA = 0x60;
    constexpr uint16_t STATUS = 0x64;
    constexpr uint16_t COMMAND = 0x64;

    constexpr uint8_t OBF = 1u << 0;
    constexpr uint8_t IBF = 1u << 1;

    constexpr uint8_t BAD_DATA = 0xE0;

    // IRQ1, IRQ12 and scan-code translation.
    constexpr uint8_t IRQ_AND_TRANSLATION = 0x43;

    constexpr uint32_t POLL_LIMIT = 2'000'000;

    static Set2Decoder decoder {};

    static Sink receiver = nullptr;

    static bool started = false;

    static bool wait_status(
        uint8_t mask,
        bool set,
        uint8_t& status
    ) {
        const uint64_t start =
            hpet::counter();

        // 200 ms, expressed in HPET counter ticks.
        const uint64_t limit =
            hpet::information().frequency_hz / 5;

        for (
            uint32_t i = 0;
            i < POLL_LIMIT;
            ++i
        ) {
            status = x86_64::in8(STATUS);

            if (status == 0xFF) {
                return false;
            }

            if (((status & mask) != 0) == set) {
                return true;
            }

            if (hpet::elapsed(
                    start,
                    hpet::counter()
                ) >= limit) {

                return false;
            }

            asm volatile(
                "pause"
                ::: "memory"
            );
        }

        return false;
    }

    static bool write_byte(
        uint16_t port,
        uint8_t value
    ) {
        uint8_t status;

        if (!wait_status(
                IBF,
                false,
                status
            )) {

            return false;
        }

        x86_64::out8(port, value);

        return true;
    }

    static bool command(uint8_t value) {
        return write_byte(
            COMMAND,
            value
        );
    }

    static bool read_byte(uint8_t& value) {
        uint8_t status;

        if (!wait_status(
                OBF,
                true,
                status
            )) {

            return false;
        }

        value = x86_64::in8(DATA);

        return !(status & BAD_DATA);
    }

    static bool drain() {
        for (unsigned i = 0; i < 64; ++i) {
            const uint8_t status =
                x86_64::in8(STATUS);

            if (status == 0xFF) {
                return false;
            }

            if (!(status & OBF)) {
                return true;
            }

            (void)x86_64::in8(DATA);
        }

        return false;
    }

    static bool read_config(uint8_t& config) {
        return command(0x20)
            && read_byte(config);
    }

    static bool write_config(uint8_t config) {
        return command(0x60)
            && write_byte(DATA, config);
    }

    static bool keyboard_command(
        uint8_t value
    ) {
        for (
            unsigned attempt = 0;
            attempt < 3;
            ++attempt
        ) {
            uint8_t reply;

            if (!write_byte(DATA, value) ||
                !read_byte(reply)) {

                return false;
            }

            // ACK.
            if (reply == 0xFA) {
                return true;
            }

            // Only retry on RESEND.
            if (reply != 0xFE) {
                return false;
            }
        }

        return false;
    }

    static Result fail(const char* reason) {
        // Inhibit the keyboard port.
        // No controller or system reset.
        (void)command(0xAD);

        return {
            Status::Failed,
            reason
        };
    }

    static void poll_thread() {
        for (;;) {

            // Bound the amount of work performed
            // during a single polling iteration.
            for (
                unsigned i = 0;
                i < 32;
                ++i
            ) {
                const uint8_t status =
                    x86_64::in8(STATUS);

                if (status == 0xFF ||
                    !(status & OBF)) {

                    break;
                }

                const uint8_t byte =
                    x86_64::in8(DATA);

                if (status & BAD_DATA) {
                    decoder.reset_prefix();
                    continue;
                }

                Event event {};

                if (!decoder.feed(byte, event)) {
                    continue;
                }

                if (event.action == Action::Pulse) {
                    receiver({
                        event.usage,
                        Action::Press
                    });

                    receiver({
                        event.usage,
                        Action::Release
                    });

                } else {
                    receiver(event);
                }
            }

            if (!sched::sleep_for_ns(
                    10'000'000
                )) {

                (void)command(0xAD);

                kernel::KLog(
                    kernel::LogLevel::Warn,
                    "PS/2 polling stopped"
                );

                return;
            }
        }
    }

    Result start(
        Sink sink,
        bool allow_unknown_controller
    ) {
        if (started || !sink) {
            return {
                Status::Failed,
                "Invalid start request"
            };
        }

        // Check whether ACPI advertises an i8042.
        acpi::Table fadt {};

        if (acpi::find_table("FACP", fadt) &&
            fadt.length >= 111 &&
            fadt.bytes[8] >= 3) {

            if (!(fadt.bytes[109] & 2)) {
                return {
                    Status::NotPresent,
                    "FADT does not advertise i8042"
                };
            }

        } else if (!allow_unknown_controller) {
            return {
                Status::Unsupported,
                "i8042 presence unknown"
            };
        }

        // We require a functioning timeout source.
        if (!hpet::available() ||
            hpet::information().frequency_hz < 5) {

            return {
                Status::Unsupported,
                "HPET timeout source unavailable"
            };
        }

        // An all-ones status suggests absent hardware.
        if (x86_64::in8(STATUS) == 0xFF) {
            return {
                Status::NotPresent,
                "Controller status is 0xFF"
            };
        }

        // Disable both ports before configuring
        // the controller.
        if (!command(0xAD) ||
            !command(0xA7) ||
            !drain()) {

            return fail(
                "Could not inhibit and drain controller"
            );
        }

        uint8_t config = 0;

        // Disable IRQ delivery and translation.
        // Verify the configuration afterwards.
        if (!read_config(config) ||
            !write_config(
                config & ~IRQ_AND_TRANSLATION
            ) ||
            !read_config(config) ||
            (config & IRQ_AND_TRANSLATION)) {

            return fail(
                "Controller configuration failed"
            );
        }

        // Enable only the first port.
        if (!command(0xAE) || !drain()) {
            return fail(
                "Could not enable keyboard port"
            );
        }

        // Disable keyboard scanning temporarily.
        if (!keyboard_command(0xF5)) {
            return fail(
                "Disable scanning failed"
            );
        }

        // Explicitly select scan-code set 2.
        if (!keyboard_command(0xF0) ||
            !keyboard_command(0x02)) {

            return fail(
                "Select scan-code set 2 failed"
            );
        }

        // Ask the keyboard which set it is using.
        uint8_t set = 0;

        if (!keyboard_command(0xF0) ||
            !keyboard_command(0x00) ||
            !read_byte(set) ||
            set != 2) {

            return fail(
                "Could not verify scan-code set 2"
            );
        }

        // Enable normal keyboard scanning.
        if (!keyboard_command(0xF4)) {
            return fail(
                "Enable scanning failed"
            );
        }

        receiver = sink;

        // create() pins the thread to the BSP.
        if (sched::create(poll_thread)
                == sched::INVALID_THREAD) {

            receiver = nullptr;

            return fail(
                "Could not create polling thread"
            );
        }

        started = true;

        return {
            Status::Ready,
            "Scan-code set 2, polling"
        };
    }

}