#include "keyboard.hpp"
#include "set2.hpp"
#include <arch/x86_64/interrupts/interrupt_guard.hpp>
#include <arch/x86_64/interrupts/interrupts.hpp>
#include <arch/x86_64/interrupts/vectors.hpp>
#include <arch/x86_64/interrupts/apic.hpp>
#include <arch/x86_64/interrupts/ioapic.hpp>
#include <arch/x86_64/interrupts/irq_routing.hpp>
#include <kernel/panic/panic.hpp>
#include <arch/x86_64/io.hpp>
#include <drivers/firmware/acpi/tables.hpp>
#include <drivers/timers/hpet.hpp>
#include <kernel/sched/scheduler.hpp>
#include <kernel/log/log.hpp>

namespace drivers::ps2 {

    namespace hpet = x86_64::hpet;
	namespace sched = kernel::scheduler;
	namespace input = kernel::input;
	namespace ioapic = x86_64::ioapic;
	namespace routing = x86_64::irq_routing;
	namespace intr = x86_64::interrupts;
	namespace apic = x86_64::apic;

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

    static input::DeviceId device =
	    input::INVALID_DEVICE;

    static bool started = false;

	static bool irq_enabled = false;

	static uint64_t irq_count = 0;

	constexpr uint8_t IRQ_VECTOR =
		x86_64::vectors::PS2_KEYBOARD;

	uint64_t interrupt_count() {
		return __atomic_load_n(
			&irq_count,
			__ATOMIC_RELAXED
		);
	}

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

    static void deliver(const Event& event) {
		const auto key =
			static_cast<input::Key>(event.usage);

		auto& queue = input::queue();

		switch (event.action) {
			case Action::Press:
				queue.submit_key(
					device,
					key,
					input::KeyAction::Press
				);
				break;

			case Action::Release:
				queue.submit_key(
					device,
					key,
					input::KeyAction::Release
				);
				break;

			case Action::Repeat:
				queue.submit_key(
					device,
					key,
					input::KeyAction::Repeat
				);
				break;

			case Action::Pulse:
				queue.submit_key(
					device,
					key,
					input::KeyAction::Press
				);

				queue.submit_key(
					device,
					key,
					input::KeyAction::Release
				);
				break;
		}
	}

	static void receive_bytes() {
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

			if (decoder.feed(byte, event)) {
				deliver(event);
			}
		}
	}

	static void poll_thread() {
		if (device == input::INVALID_DEVICE) {
			return;
		}

		for (;;) {
			receive_bytes();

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

	static bool irq_begin(uint8_t vector) {
		return vector == IRQ_VECTOR &&
			apic::in_service(vector);
	}

	static void irq_handler(
		const x86_64::ExceptionFrame&
	) {
		if (irq_enabled) {
			receive_bytes();
		}
	}

	static void irq_end(uint8_t) {
		if (!apic::end_of_interrupt()) {
			kernel::panic(
				"PS/2 interrupt EOI failed"
			);
		}

		__atomic_add_fetch(
			&irq_count,
			1,
			__ATOMIC_RELAXED
		);
	}

	// Scanning disabled, controller IRQ bits clear,
	// executing on the BSP with IF clear.
	//
	// true:
	//   IRQ setup succeeded, or polling fallback is safe.
	//
	// false:
	//   Could not restore the controller safely.
	static bool prepare_irq(
		uint8_t config,
		routing::LegacyRoute& route,
		const char*& fallback
	) {
		fallback = routing::isa_route(
			1,
			route
		);

		if (fallback) {
			return true;
		}

		// Install the handler before any possibility
		// of interrupt delivery.
		if (!intr::install(
				IRQ_VECTOR,
				irq_handler,
				{
					irq_begin,
					irq_end
				}
			)) {

			fallback =
				"PS/2 interrupt vector unavailable";

			return true;
		}

		fallback =
			ioapic::configure_fixed_masked(
				route.gsi,
				IRQ_VECTOR,
				apic::initial_id(),
				route.active_low,
				route.level_triggered
			);

		if (fallback) {
			return true;
		}

		fallback = ioapic::set_fixed_mask(
			route.gsi,
			false
		);

		if (!fallback) {
			uint8_t actual = 0;

			if (!write_config(config | 1u) ||
				!read_config(actual) ||
				(actual & IRQ_AND_TRANSLATION) != 1u ||
				(actual & (1u << 4))) {

				fallback =
					"i8042 IRQ1 enable/readback failed";
			}
		}

		if (!fallback) {
			return true;
		}

		const char* mask_error =
			ioapic::set_fixed_mask(
				route.gsi,
				true
			);

		uint8_t actual = 0;

		const bool quiet =
			write_config(
				config & ~IRQ_AND_TRANSLATION
			) &&
			read_config(actual) &&
			!(actual &
				(IRQ_AND_TRANSLATION |
				(1u << 4)));

		// Keep the installed ISR: an interrupt might
		// already be pending in the local APIC.
		return !mask_error && quiet;
	}

	Result start(
		bool allow_unknown_controller,
		bool prefer_irq
	) {
		if (started) {
			return {
				Status::Failed,
				"Keyboard already started"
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

               routing::LegacyRoute route {};

        const char* fallback = nullptr;

        bool interrupt_mode = false;

        uint8_t runtime_config = 0;

        {
            x86_64::InterruptGuard irq;

            if (input::queue().statistics().keyboards >=
                input::MAX_KEYBOARDS) {

                return fail(
                    "Keyboard registry full"
                );
            }

            // Read the configuration with the first
            // port enabled and keyboard scanning off.
            if (!read_config(runtime_config) ||
                (runtime_config &
                    (IRQ_AND_TRANSLATION |
                     (1u << 4)))) {

                return fail(
                    "Runtime keyboard configuration invalid"
                );
            }

            if (prefer_irq) {
                if (!prepare_irq(
                        runtime_config,
                        route,
                        fallback
                    )) {

                    return fail(
                        "Could not restore polling configuration"
                    );
                }

                interrupt_mode =
                    fallback == nullptr;
            }

            // IF must remain clear while we read
            // the F4 acknowledgement.

            auto abort_start =
                [&](const char* reason) -> Result {

                    if (interrupt_mode) {
                        const char* mask_error =
                            ioapic::set_fixed_mask(
                                route.gsi,
                                true
                            );

                        (void)command(0xAD);

                        const bool quiet =
                            write_config(
                                (runtime_config &
                                 ~IRQ_AND_TRANSLATION) |
                                (1u << 4)
                            );

                        if (mask_error || !quiet) {
                            return {
                                Status::Failed,
                                "PS/2 interrupt cleanup incomplete"
                            };
                        }
                    }

                    return fail(reason);
                };

            if (!keyboard_command(0xF4)) {
                return abort_start(
                    "Enable scanning failed"
                );
            }

            // Only create the polling thread if
            // we aren't using hardware interrupts.
            if (!interrupt_mode &&
                sched::create(poll_thread) ==
                    sched::INVALID_THREAD) {

                return abort_start(
                    "Could not create polling thread"
                );
            }

            device =
                input::queue().register_keyboard();

            if (device == input::INVALID_DEVICE) {
                return abort_start(
                    "Could not register keyboard"
                );
            }

            irq_enabled = interrupt_mode;

            started = true;
        }

        if (fallback) {
            kernel::KLog(
                kernel::LogLevel::Warn,
                "PS/2 IRQ1 unavailable: %s; using polling",
                fallback
            );
        }

        if (interrupt_mode) {
            kernel::KLog(
                kernel::LogLevel::Ok,
                "PS/2 IRQ1: GSI %u -> vector %02x, APIC %u (%s/%s)",
                route.gsi,
                unsigned(IRQ_VECTOR),
                apic::initial_id(),
                route.active_low ? "low" : "high",
                route.level_triggered ? "level" : "edge"
            );
        }

        return {
            Status::Ready,

            interrupt_mode
                ? "Scan-code set 2, interrupts"
                : "Scan-code set 2, polling",

            device
        };
    }

}