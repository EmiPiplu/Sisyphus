#include <drivers/serial/serial.hpp>
#include <arch/x86_64/cpu/idle.hpp>
#include <boot/sentinel/boot_snapshot.hpp>
#include "config.hpp"
#include <kernel/init/init.hpp>
#include <kernel/log/log.hpp>
#include <tests/selftest.hpp>
#include <kernel/panic/panic.hpp>
#include <kernel/sched/scheduler.hpp>
#include <graphics/statusbar.hpp>
#include <arch/x86_64/interrupts/ipi.hpp>
#include <arch/x86_64/paging/paging.hpp>
#include <arch/x86_64/smp/smp.hpp>
#include <arch/x86_64/interrupts/apic.hpp>
#include <arch/x86_64/smp/panic_smp.hpp>
#include <kernel/sync/output_guard.hpp>
#include <kernel/input/input.hpp>
#include <drivers/input/ps2/keyboard.hpp>
#include <kernel/shell/shell.hpp>
#include <drivers/iommu/iommu.hpp>
#include <memory/dma.hpp>
#include <drivers/usb/xhci/runtime.hpp>
#include <fs/sysfs.hpp>
#include <fs/devfs.hpp>
#include <storage/block.hpp>

extern "C" [[noreturn]]
void kernel_main(const void* boot_info) {
    serial::init();

    using kernel::KLog;
    using kernel::LogLevel;

    KLog(LogLevel::Info, "Starting Sisyphus");
    KLog(LogLevel::Debug, "Boot block at %p", const_cast<void*>(boot_info));

    boot::BootSnapshot snapshot {};
    kernel::init::cpu();

    if (!x86_64::panic_smp::register_cpu(
            0, x86_64::apic::initial_id()
        )) {
        kernel::panic("Failed to register BSP for panic stop");
    }

    kernel::init::boot_block(boot_info, snapshot);
    kernel::init::memory(snapshot);
    kernel::init::resources(snapshot);
    kernel::init::display(snapshot);
	kernel::init::acpi_tables(snapshot);
    kernel::init::platform(snapshot);
	kernel::init::timers(snapshot);
	kernel::init::tsc();
	kernel::init::clocksource();
	kernel::init::rtc();

	drivers::iommu::discover(snapshot);

	memory::dma::initialise();

	kernel::init::usb(snapshot);
	kernel::init::nvme(snapshot);
	kernel::init::smp_paging();

    if (!kernel::scheduler::initialise()) {
        kernel::panic(
            "Failed to initialise scheduler"
        );
    }

    KLog(
        LogLevel::Ok,
        "Scheduler initialised"
    );

    kernel::init::smp_startup();
	if (x86_64::ipi::test_all()) {
		KLog(
			LogLevel::Ok,
			"IPI delivery verification PASSED"
		);

		if (x86_64::smp::count() > 1) {
			if (!x86_64::paging::enable_smp_mutations()) {
				kernel::panic(
					"Failed to enable SMP paging mutations"
				);
			}

			KLog(
				LogLevel::Ok,
				"BSP page-table mutations enabled"
			);

			if (config::RUN_SELF_TESTS) {
				if (!selftest::initialise_smp_paging()) {
					kernel::panic(
						"Failed to install SMP paging test",
						kernel::PanicCode::PagingInitialisation
					);
				}
			}

			if constexpr (config::RUN_SELF_TESTS) {
				selftest::tlb_shootdowns();
			}
			if (config::RUN_SELF_TESTS) {
				selftest::smp_paging();
			}
		}

	} else {
		KLog(
			LogLevel::Warn,
			"IPI delivery verification FAILED"
		);

		KLog(
			LogLevel::Warn,
			"SMP paging mutations remain sealed"
		);
	}
    
	if constexpr (config::RUN_LOG_DEMO) {
        selftest::log_demo();
    }

	if constexpr (config::RUN_SELF_TESTS) {
        selftest::block_devices();
    }

    storage::block::seal();

	if (vfs::sysfs::mount()) {
        KLog(
            LogLevel::Ok,
            "VFS: mounted /sys"
        );
    } else {
        KLog(
            LogLevel::Warn,
            "VFS: failed to mount /sys"
        );
    }

	if (vfs::devfs::mount()) {
        KLog(
            LogLevel::Ok,
            "VFS: mounted /dev"
        );
    } else {
        KLog(
            LogLevel::Warn,
            "VFS: failed to mount /dev"
        );
    }

    KLog(LogLevel::Ok, "Kernel initialisation complete");
    KLog(LogLevel::Info, "Welcome to Sisyphus.");

    if constexpr (
        config::PANIC_DEMO ==
        config::PanicDemo::Manual
    ) {
        kernel::panic(
            "The summit is not what we expected."
        );
    } else if constexpr (
        config::PANIC_DEMO ==
        config::PanicDemo::InvalidOpcode
    ) {
        asm volatile("ud2" ::: "memory");
    } else if constexpr (
        config::PANIC_DEMO ==
        config::PanicDemo::RemoteNmi
    ) {
        const auto* cpu = x86_64::smp::processor_at(1);

        if (!cpu || !x86_64::ipi::ready() ||
            x86_64::smp::ap_stage(1) !=
                x86_64::smp::ApStage::Parked) {
            kernel::panic("Remote panic demo requires a ready AP");
        }

        // Prove the panic reporter can bypass a lock stranded on the BSP.
        kernel::output::Guard output_guard;

        if (const char* error = x86_64::apic::send_nmi(cpu->apic_id)) {
            kernel::panic(error);
        }

        // IF is still clear here. The AP must stop us with an NMI.
        for (uint32_t i = 0; i < 50'000'000; ++i) {
            asm volatile("pause" ::: "memory");
        }

        kernel::panic("Remote panic demo timed out");
    }

	kernel::init::timer_interrupts();

	if constexpr (config::RUN_SELF_TESTS) {
		selftest::scheduler();
	}

	if (!kernel::scheduler::enable_preemption()) {
		kernel::panic(
			"Failed to enable scheduler preemption"
		);
	}

	KLog(
		LogLevel::Ok,
		"Preemptive scheduler enabled"
	);

    if constexpr (config::RUN_SELF_TESTS) {
        selftest::preemption();

        selftest::sleeping();

        selftest::smp_scheduler();
    }

	kernel::init::ap_preemption();

	if constexpr (config::RUN_SELF_TESTS) {
		selftest::smp_runtime();
		selftest::thread_pool();
		selftest::input();
		selftest::keyboard_layout();
	}

	KLog(
		LogLevel::Ok,
		"Input subsystem ready (%u event slots)",
		static_cast<unsigned>(
			kernel::input::QUEUE_CAPACITY
		)
	);

	if constexpr (config::ENABLE_PS2_KEYBOARD) {

		const auto result = drivers::ps2::start(
			config::PS2_PROBE_UNKNOWN_CONTROLLER,
			config::PS2_USE_INTERRUPTS
		);

		switch (result.status) {

			case drivers::ps2::Status::Ready:

				KLog(
					LogLevel::Ok,
					"PS/2 keyboard initialised: %s (device %u)",
					result.detail,
					unsigned(result.device)
				);

				break;

			case drivers::ps2::Status::NotPresent:

				KLog(
					LogLevel::Info,
					"PS/2 skipped: %s",
					result.detail
				);

				break;

			case drivers::ps2::Status::Unsupported:

				KLog(
					LogLevel::Info,
					"PS/2 unsupported: %s",
					result.detail
				);

				break;

			case drivers::ps2::Status::Failed:

				KLog(
					LogLevel::Warn,
					"PS/2 initialisation failed: %s",
					result.detail
				);

				break;
		}
	}

	if constexpr (config::RUN_INPUT_DEMO) {
		if (kernel::input::queue().statistics().keyboards != 0) {

			if (selftest::start_input_demo()) {
				KLog(
					LogLevel::Ok,
					"Keyboard input demo started"
				);

			} else {
				KLog(
					LogLevel::Warn,
					"Could not start input demo"
				);
			}
		}
	}

	drivers::usb::xhci::start_service();

	if (graphics::statusbar::available()) {
		if (graphics::statusbar::start()) {
			KLog(
				LogLevel::Ok,
				"Status bar clock thread started"
			);
		} else {
			KLog(
				LogLevel::Warn,
				"Status bar clock unavailable"
			);
		}
	}

	if constexpr (
		config::FRAMEBUFFER_HAMMER !=
		config::FramebufferHammerMode::Disabled
	) {
		selftest::framebuffer_hammer();
	}

	if constexpr (config::RUN_KERNEL_SHELL) {
		if (kernel::shell::start()) {
			KLog(
				LogLevel::Ok,
				"Kernel shell thread started"
			);
		} else {
			KLog(
				LogLevel::Warn,
				"Kernel shell failed to start"
			);
		}
	}

	x86_64::idle();

}
