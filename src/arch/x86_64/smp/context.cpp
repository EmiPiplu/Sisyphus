#include "internal.hpp"
#include <arch/x86_64/interrupts/vectors.hpp>
#include <arch/x86_64/interrupts/apic.hpp>
#include <arch/x86_64/exceptions/exceptions.hpp>
#include <arch/x86_64/cpu/registers.hpp>
#include <arch/x86_64/cpu/gdt.hpp>
#include <arch/x86_64/cpu/percpu.hpp>
#include "panic_smp.hpp"
#include <memory/heap.hpp>
#include <kernel/log/log.hpp>
#include <kernel/sched/scheduler.hpp>
#include <tests/smp_memory.hpp>
#include <config.hpp>

extern "C" void ap_early_fault();

inline void* operator new(
    size_t,
    void* address
) noexcept {
    return address;
}

namespace x86_64::smp {

    using namespace detail;

    namespace detail {

        static ApContext* contexts[MAX_PROCESSORS] {};

        static bool prepare_context(ApContext& context) {
            descriptors::prepare_gdt(context.tables.gdt);

            const descriptors::IstStacks stacks {{
                descriptors::stack_range(context.ist[0]),
                descriptors::stack_range(context.ist[1]),
                descriptors::stack_range(context.ist[2])
            }};

            if (!descriptors::prepare_tss(
                    context.tables,
                    context.index,
                    stack_top(context),
                    stacks)) {

                return false;
            }

            __atomic_store_n(
                &context.stage,
                static_cast<uint32_t>(ApStage::Prepared),
                __ATOMIC_RELEASE
            );

            return true;
        }

        alignas(16) static descriptors::Idt early_idt {};

        static void prepare_early_idt() {
            const uint64_t default_handler =
                reinterpret_cast<uint64_t>(&ap_early_fault);

            for (unsigned i = 0; i < vectors::COUNT; ++i) {
                uint64_t handler = default_handler;

                // Only install the interrupt paths
                // explicitly supported on APs.
                if (i < vectors::EXCEPTION_LIMIT ||
					i == vectors::IPI_PROBE ||
					i == vectors::IPI_TLB ||
					i == vectors::IPI_PAGING_TEST ||
					i == vectors::IPI_RESCHEDULE ||
					i == vectors::SCHED_YIELD ||
					i == vectors::LAPIC_TIMER ||
					i == vectors::LAPIC_SPURIOUS) {

					handler = sisyphus_isr_table[i];
				}

                early_idt[i] = descriptors::interrupt_gate(
                    handler,
                    descriptors::emergency_ist(
                        static_cast<uint8_t>(i)
                    )
                );
            }
        }

        static void publish(
            ApContext& context,
            ApStage stage
        ) {
            __atomic_store_n(
                &context.stage,
                static_cast<uint32_t>(stage),
                __ATOMIC_RELEASE
            );
        }

        ApContext* context_at(uint32_t index) {
            return index < count() ? contexts[index] : nullptr;
        }

        const char* prepare_contexts() {
            prepare_early_idt();


            // Allocate all permanent AP resources before
            // copying the kernel's paging root.
            for (uint32_t i = 1; i < count(); ++i) {
                if (contexts[i]) {
                    return "AP context already allocated";
                }

                void* storage =
                    memory::heap::allocate(sizeof(ApContext));

                if (!storage) {
                    return "No memory for AP context";
                }

                contexts[i] = new (storage) ApContext {};

                contexts[i]->expected_id = processor_at(i)->apic_id;
                contexts[i]->observed_id = UINT32_MAX;

                contexts[i]->index = i;

                if (!percpu::prepare(
                        i,
                        processor_at(i)->apic_id
                    )) {

                    return "Failed to prepare per-CPU record";
                }

                if (!prepare_context(*contexts[i])) {
                    return "Failed to prepare AP descriptor tables";
                }
            }

            return nullptr;
        }

        extern "C" [[noreturn]] void ap_kernel_entry(
            ApContext* context,
            uint64_t kernel_cr3
        ) {
            const auto gdtr = descriptors::pointer(
                context->tables.gdt
            );

            const auto idtr = descriptors::pointer(early_idt);

            // The trampoline's segment selectors already match.
            descriptors::load_gdt(gdtr);
            descriptors::load_task_register();
            descriptors::load_idt(idtr);

            write_cr3(kernel_cr3);

			context->observed_id = apic::initial_id();

			// The permanent stack, descriptor tables and
			// kernel page tables are now active.
			//
			// We no longer depend on the trampoline.

			publish(*context, ApStage::Entered);

            // Verify the newly established environment.
            const auto actual_gdt = descriptors::read_gdt();
            const auto actual_idt = descriptors::read_idt();

            const auto segments = descriptors::read_segments();

            const auto tr = descriptors::read_task_register();

            const auto access = descriptors::tss_access_byte(
                context->tables.gdt
            );

			context->gs_verified =
                context->observed_id == context->expected_id
                && percpu::activate(context->index)
                && percpu::current()->apic_id
                    == context->observed_id;

            context->lock_probe_ok = true;

            if constexpr (config::RUN_SELF_TESTS) {
                // The BSP owns this lock throughout startup.
                // Never spin waiting for it.

                context->lock_probe_ok = probe_startup_lock();
            }

            auto& verification = context->verification;

			verification = {};

			verification.cs = segments.cs;
			verification.ds = segments.ds;
			verification.es = segments.es;
			verification.ss = segments.ss;

			verification.tr = tr;
			verification.tss_access = access;

			verification.cr3 = read_cr3();
			verification.rsp = read_rsp();

			if (context->observed_id != context->expected_id) {
				verification.failures |= VERIFY_APIC_ID;
			}

			if (verification.cr3 != kernel_cr3) {
				verification.failures |= VERIFY_CR3;
			}

			if (!descriptors::same_pointer(actual_gdt, gdtr)) {
				verification.failures |= VERIFY_GDTR;
			}

			if (!descriptors::same_pointer(actual_idt, idtr)) {
				verification.failures |= VERIFY_IDTR;
			}

			if (!descriptors::kernel_segments(segments)) {
				verification.failures |= VERIFY_SEGMENTS;
			}

			if (tr != gdt::TSS_SELECTOR) {
				verification.failures |= VERIFY_TR;
			}

			if (access != 0x8B) {
				verification.failures |= VERIFY_TSS_BUSY;
			}

			if (!context->gs_verified) {
				verification.failures |= VERIFY_GS;
			}

			if (!context->lock_probe_ok) {
				verification.failures |= VERIFY_LOCK;
			}

			if (verification.rsp <
					reinterpret_cast<uint64_t>(context->stack) ||
				verification.rsp >= stack_top(*context)) {

				verification.failures |= VERIFY_STACK;
			}

			const bool valid =
				verification.failures == 0;

			bool irq_ready = valid;

            if (valid) {
                if (const char* error =
                        apic::configure_ap(
							context->expected_id,
							&context->verification.lvt
						)) {

                    // No normal shared output before registration.
                    context->lapic_error = error;
                    irq_ready = false;
                }
            }

            if (irq_ready) {
				irq_ready = panic_smp::register_cpu(
					context->index,
					context->expected_id
				);

				if (!irq_ready) {
					context->lapic_error =
						"AP panic registration failed";
				}
			}

            if constexpr (config::RUN_SELF_TESTS) {
                context->memory_probe_ok =
                    irq_ready && selftest::smp_memory::run(context->index);
            }

            if constexpr (
                config::RUN_SELF_TESTS &&
                config::RUN_SMP_OUTPUT_TEST
            ) {
                if (irq_ready) {
                    const auto* cpu = percpu::current();

                    kernel::KLog(
                        kernel::LogLevel::Ok,
                        "Hello from CPU %u (APIC ID=%u)",
                        cpu->index,
                        cpu->apic_id
                    );
                }
            }

            if (irq_ready &&
                !kernel::scheduler::register_ap()) {

                context->lapic_error =
                    "AP scheduler registration failed";

                irq_ready = false;
            }

            publish(
                *context,
                irq_ready
                    ? ApStage::Parked
                    : ApStage::Failed
            );

            if (!irq_ready) {
                for (;;) {
                    asm volatile(
                        "cli; hlt"
                        ::: "memory", "cc"
                    );
                }
            }

            const bool halt_supported =
				apic::timer_always_running();

			for (;;) {
				if (kernel::scheduler::ap_idle_work()) {
					kernel::scheduler::yield();
					continue;
				}

				if (!kernel::scheduler::local_preemption_enabled() ||
					halt_supported) {

					asm volatile(
						"sti\n\t"
						"hlt\n\t"
						"cli"
						::: "memory", "cc"
					);

				} else {
					asm volatile(
						"sti\n\t"
						"nop\n\t"
						"pause\n\t"
						"cli"
						::: "memory", "cc"
					);
				}
			}
        }

    }

    ApStage ap_stage(uint32_t index) {
        if (!index ||
            index >= count() ||
            !contexts[index]) {
            return ApStage::NotPrepared;
        }

        return static_cast<ApStage>(
            __atomic_load_n(
                &contexts[index]->stage,
                __ATOMIC_ACQUIRE
            )
        );
    }

}
