#include "smp.hpp"
#include <arch/x86_64/interrupts/apic.hpp>
#include "panic_smp.hpp"
#include <arch/x86_64/paging/tlb.hpp>
#include <kernel/log/log.hpp>
#include <arch/x86_64/interrupts/ipi.hpp>
#include <arch/x86_64/exceptions/exceptions.hpp>
#include <boot/sentinel/interrupt_topology.hpp>
#include <boot/sentinel/boot_protocol.hpp>
#include <arch/x86_64/paging/paging.hpp>
#include <memory/physical.hpp>
#include <boot/sentinel/boot_snapshot.hpp>
#include <lib/memory.hpp>
#include <arch/x86_64/cpu/registers.hpp>
#include <arch/x86_64/cpu/gdt.hpp>
#include <memory/heap.hpp>
#include <kernel/time/clocksource.hpp>
#include <arch/x86_64/cpu/percpu.hpp>
#include <stddef.h>
#include <kernel/sync/spinlock.hpp>
#include <config.hpp>
#include <kernel/panic/panic.hpp>

extern "C" {
    extern const uint8_t ap_trampoline_start[];
    extern const uint8_t ap_trampoline_marker[];
    extern const uint8_t ap_trampoline_parameters[];
    extern const uint8_t ap_trampoline_end[];
	void ap_early_fault();
}

inline void* operator new(
    size_t,
    void* address
) noexcept {
    return address;
}

namespace x86_64::smp {

    static Processor processors[MAX_PROCESSORS] {};
    static uint32_t processor_count = 0;
	static TrampolinePage trampoline {};
	struct TrampolineParameters {
		uint32_t bootstrap_cr3;
		uint32_t reserved;

		uint64_t pat;
		uint64_t stack_top;
		uint64_t context;
		uint64_t kernel_cr3;
		uint64_t entry;
	};

	static_assert(sizeof(TrampolineParameters) == 48);

	static_assert(offsetof(TrampolineParameters, pat) == 8);
	static_assert(offsetof(TrampolineParameters, stack_top) == 16);
	static_assert(offsetof(TrampolineParameters, context) == 24);
	static_assert(offsetof(TrampolineParameters, kernel_cr3) == 32);
	static_assert(offsetof(TrampolineParameters, entry) == 40);

	const char* stage_name(ApStage stage) {
		switch (stage) {
			case ApStage::NotPrepared:
				return "not prepared";

			case ApStage::Prepared:
				return "prepared";

			case ApStage::Entered:
				return "entered C++";

			case ApStage::Parked:
				return "parked";

			case ApStage::Failed:
				return "failed verification";
		}

		return "unknown";
	}

	const char* marker_name(uint32_t marker) {
		switch (marker) {
			case 0:
				return "not entered";

			case 0x54535041:
				return "real mode";

			case 0x32334D50:
				return "protected mode";

			case 0x34364D4C:
				return "long mode";

			case 0x21544150:
				return "PAT mismatch";

			case 0x21335243:
				return "invalid bootstrap CR3";
		}

		return "unknown";
	}

	enum class WaitResult {
		Reached,
		Elapsed,
		ClockError
	};

	template<typename Predicate>
	static WaitResult wait_until(
		uint64_t timeout_ns,
		Predicate predicate
	) {
		namespace time = kernel::time;

		if (!time::healthy()) {
			return WaitResult::ClockError;
		}

		const uint64_t start = time::monotonic_ns();

		for (uint32_t i = 0; i < 20'000'000; ++i) {
			if (predicate()) {
				return WaitResult::Reached;
			}

			const uint64_t now = time::monotonic_ns();

			if (!time::healthy()) {
				return WaitResult::ClockError;
			}

			if (now - start >= timeout_ns) {
				return WaitResult::Elapsed;
			}

			asm volatile("pause" ::: "memory");
		}

		return WaitResult::ClockError;
	}

	struct [[gnu::packed]] ApTss {
		uint32_t reserved0;

		uint64_t rsp[3];

		uint64_t reserved1;

		uint64_t ist[7];

		uint64_t reserved2;
		uint16_t reserved3;
		uint16_t iomap_base;
	};

	static_assert(sizeof(ApTss) == 104);
	static_assert(offsetof(ApTss, ist) == 36);
	static_assert(offsetof(ApTss, iomap_base) == 102);

	struct alignas(16) ApContext {
		uint32_t stage;

		uint32_t expected_id;
		uint32_t observed_id;

		uint32_t index;
		bool gs_verified;

		bool lock_probe_ok;
		bool memory_probe_ok;
		const char* lapic_error;

		uint64_t gdt[5];
		ApTss tss;

		alignas(16) uint8_t stack[16 * 1024];
		alignas(16) uint8_t ist[3][4096];
	};

	static ApContext* contexts[MAX_PROCESSORS] {};
	static uint32_t selected_ap = 0;
	static bool startup_blocked = false;
	static kernel::sync::SpinLock startup_probe_lock;

	static uint64_t stack_top(const ApContext& context) {
		return reinterpret_cast<uint64_t>(
			context.stack + sizeof(context.stack)
		);
	}

	static void prepare_context(ApContext& context) {
		// Kernel code and data descriptors.
		context.gdt[1] = 0x00AF9B000000FFFFull;
		context.gdt[2] = 0x00CF93000000FFFFull;

		context.tss.rsp[0] = stack_top(context);

		for (uint32_t i = 0; i < 3; ++i) {
			context.tss.ist[i] =
				reinterpret_cast<uint64_t>(
					context.ist[i] + sizeof(context.ist[i])
				);
		}

		context.tss.iomap_base = sizeof(ApTss);

		const auto base = reinterpret_cast<uint64_t>(
			&context.tss
		);

		constexpr uint64_t limit = sizeof(ApTss) - 1;

		// Available 64-bit TSS descriptor.
		context.gdt[3] =
			(limit & 0xFFFFull)
			| ((base & 0xFFFFFFull) << 16)
			| (0x89ull << 40)
			| (((limit >> 16) & 0xFull) << 48)
			| (((base >> 24) & 0xFFull) << 56);

		context.gdt[4] = base >> 32;

		__atomic_store_n(
			&context.stage,
			static_cast<uint32_t>(ApStage::Prepared),
			__ATOMIC_RELEASE
		);
	}

	struct EarlyGate {
		uint16_t offset_low;
		uint16_t selector;

		uint8_t ist;
		uint8_t attributes;

		uint16_t offset_middle;
		uint32_t offset_high;
		uint32_t reserved;
	};

	static_assert(sizeof(EarlyGate) == 16);
	static_assert(offsetof(EarlyGate, offset_high) == 8);

	alignas(16) static EarlyGate early_idt[256] {};

	static void prepare_early_idt() {
		const uint64_t default_handler =
			reinterpret_cast<uint64_t>(
				&ap_early_fault
			);

		for (unsigned i = 0; i < 256; ++i) {
			uint64_t handler = default_handler;

			// Processor exceptions (including NMI) and
			// the interrupt vectors currently safe on APs.
			if (i < 32 ||
				i == ipi::PROBE_VECTOR ||
				i == ipi::TLB_VECTOR ||
				i == ipi::PAGING_TEST_VECTOR ||
				i == 0xFF) {

				handler = sisyphus_isr_table[i];
			}

			uint8_t ist = 0;

			if (i == 8) {
				ist = 1; // Double fault.
			} else if (i == 2) {
				ist = 2; // NMI.
			} else if (i == 18) {
				ist = 3; // Machine check.
			}

			early_idt[i] = {
				static_cast<uint16_t>(handler),

				gdt::KERNEL_CODE,

				ist,
				0x8E,

				static_cast<uint16_t>(handler >> 16),
				static_cast<uint32_t>(handler >> 32),

				0
			};
		}
	}

	ApStage ap_stage(uint32_t index) {
		if (!index ||
			index >= processor_count ||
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

    const char* discover(
        const boot::InterruptTopology& topology,
        const apic::Info& local
    ) {
        if (processor_count) {
            return "SMP discovery already completed";
        }

        if (!local.bsp ||
            local.mode == apic::Mode::Disabled) {
            return "SMP discovery requires the BSP";
        }

        if (!topology.processors ||
            !topology.processor_count ||
            topology.processor_count > MAX_PROCESSORS) {
            return "Invalid processor inventory";
        }

        const uint8_t* bsp_record = nullptr;
        uint32_t enabled = 0;

        for (uint32_t i = 0;
             i < topology.processor_count; ++i) {

            const auto* record =
                topology.processors + i * 16;

            const uint32_t flags =
                boot::read_u32(record + 8);

            if (!(flags & 1u)) {
                continue;
            }

            ++enabled;

            if (boot::read_u32(record) == local.id) {
                bsp_record = record;
            }
        }

        if (!bsp_record) {
            return "BSP missing from enabled processors";
        }

        if (enabled != topology.enabled_processor_count) {
            return "Enabled processor count mismatch";
        }

        processors[0] = {
            local.id,
            boot::read_u32(bsp_record + 4),
            State::Online
        };

        uint32_t next = 1;

        for (uint32_t i = 0;
             i < topology.processor_count; ++i) {

            const auto* record =
                topology.processors + i * 16;

            if (!(boot::read_u32(record + 8) & 1u) ||
                record == bsp_record) {
                continue;
            }

            processors[next++] = {
                boot::read_u32(record),
                boot::read_u32(record + 4),
                State::Offline
            };
        }

        processor_count = next;

        return nullptr;
    }

    uint32_t count() {
        return processor_count;
    }

    const Processor* processor_at(uint32_t index) {
        if (index >= processor_count) {
            return nullptr;
        }

        return &processors[index];
    }

	const char* prepare_trampoline(
		const boot::BootSnapshot& snapshot
	) {
		namespace phys = memory::physical;

		if (processor_count < 2 ||
			trampoline.physical) {

			return "Invalid trampoline preparation state";
		}

		const auto start = reinterpret_cast<uintptr_t>(
			ap_trampoline_start
		);

		const auto end = reinterpret_cast<uintptr_t>(
			ap_trampoline_end
		);

		const auto marker = reinterpret_cast<uintptr_t>(
			ap_trampoline_marker
		);

		const auto parameters =
			reinterpret_cast<uintptr_t>(
				ap_trampoline_parameters
			);

		constexpr uint32_t STACK_RESERVE = 1024;

		if (end <= start ||
			end - start > phys::PAGE_SIZE - STACK_RESERVE ||
			marker < start ||
			marker >= end ||
			end - marker < sizeof(uint32_t) ||
			((marker - start) & 3u) ||

			parameters < marker + sizeof(uint32_t) ||
			parameters >= end ||
			end - parameters < sizeof(TrampolineParameters) ||
			((parameters - start) & 7u)) {

			return "Invalid trampoline image layout";
		}

		const auto image_size =
			static_cast<uint32_t>(end - start);

		const auto marker_offset =
			static_cast<uint32_t>(marker - start);

		uint64_t physical = 0;

		if (!phys::allocate_low_page(physical)) {
			return "No suitable low-memory page";
		}

		const uint64_t direct_offset =
			boot::read_u64(snapshot.paging.payload + 8);

		const uint64_t virtual_address =
			direct_offset + physical;

		paging::Translation mapping {};

		if (!paging::translate(virtual_address, mapping) ||
			mapping.physical != physical ||
			!mapping.writable ||
			mapping.executable ||
			mapping.user_accessible) {

			phys::free_page(physical);

			return "Invalid trampoline direct mapping";
		}

		auto* words =
			reinterpret_cast<volatile uint64_t*>(
				virtual_address
			);

		// Verify access at both ends of the page.
		constexpr uint32_t last =
			phys::PAGE_SIZE / 8 - 1;

		words[0] = 0x123456789ABCDEF0ull;
		words[last] = 0xFEDCBA9876543210ull;

		const bool verified =
			words[0] == 0x123456789ABCDEF0ull &&
			words[last] == 0xFEDCBA9876543210ull;

		// Clear the entire page.
		for (uint32_t i = 0; i <= last; ++i) {
			words[i] = 0;
		}

		if (!verified) {
			// Do not return a suspect page to the allocator.
			return "Trampoline memory verification failed";
		}

		auto* destination =
			reinterpret_cast<void*>(virtual_address);

		memcpy(
			destination,
			ap_trampoline_start,
			image_size
		);

		if (memcmp(
				destination,
				ap_trampoline_start,
				image_size
			) != 0) {

			return "Trampoline image copy verification failed";
		}

		const auto* startup_marker =
			reinterpret_cast<const volatile uint32_t*>(
				virtual_address + marker_offset
			);

		if (*startup_marker != 0) {
			return "Unexpected initial trampoline marker";
		}

		trampoline = {
			physical,
			virtual_address,
			image_size,
			marker_offset,
			static_cast<uint32_t>(parameters - start)
		};

		return nullptr;
	}

	struct MemoryProbe {
		static constexpr unsigned COUNT = 4;

		uint64_t pages[COUNT] {};
		void* blocks[COUNT] {};

		uint64_t tag = 0;

		bool acquire(uint64_t value) {
			tag = value;

			for (unsigned i = 0; i < COUNT; ++i) {
				if (!memory::physical::allocate_page(
						pages[i]
					)) {
					return false;
				}

				auto* page =
					reinterpret_cast<volatile uint64_t*>(
						paging::DIRECT_MAP_OFFSET + pages[i]
					);

				page[0] = tag ^ i;
				page[511] = ~(tag ^ i);

				blocks[i] =
					memory::heap::allocate(64 * (i + 1));

				if (!blocks[i]) {
					return false;
				}

				auto* block =
					static_cast<volatile uint64_t*>(blocks[i]);

				block[0] = ~(tag ^ i);
				block[7] = tag ^ i;
			}

			return true;
		}

		bool finish() {
			bool ok = true;

			// Verify all allocations before releasing any.
			for (unsigned i = 0; i < COUNT; ++i) {
				if (pages[i]) {
					auto* page =
						reinterpret_cast<volatile uint64_t*>(
							paging::DIRECT_MAP_OFFSET + pages[i]
						);

					if (page[0] != (tag ^ i) ||
						page[511] != ~(tag ^ i)) {
						ok = false;
					}
				}

				if (blocks[i]) {
					auto* block =
						static_cast<volatile uint64_t*>(
							blocks[i]
						);

					if (block[0] != ~(tag ^ i) ||
						block[7] != (tag ^ i)) {
						ok = false;
					}
				}
			}

			// Release everything, including partially acquired batches.
			for (unsigned i = 0; i < COUNT; ++i) {
				if (blocks[i] &&
					!memory::heap::release(blocks[i])) {
					ok = false;
				}

				if (pages[i] &&
					!memory::physical::free_page(pages[i])) {
					ok = false;
				}
			}

			return ok;
		}
	};

	static bool memory_probe(uint32_t cpu) {
		for (uint64_t round = 0; round < 32; ++round) {
			MemoryProbe probe {};

			const bool acquired = probe.acquire(
				0xC0DE000000000000ull
				| (uint64_t(cpu) << 32)
				| (round << 8)
			);

			const bool intact = probe.finish();

			if (!acquired || !intact) {
				return false;
			}
		}

		return true;
	}

	extern "C" [[noreturn]] void ap_kernel_entry(
		ApContext* context,
		uint64_t kernel_cr3
	) {
		publish(*context, ApStage::Entered);

		const gdt::DescriptorTablePointer gdtr {
			static_cast<uint16_t>(
				sizeof(context->gdt) - 1
			),
			reinterpret_cast<uint64_t>(context->gdt)
		};

		const gdt::DescriptorTablePointer idtr {
			static_cast<uint16_t>(
				sizeof(early_idt) - 1
			),
			reinterpret_cast<uint64_t>(early_idt)
		};

		// CS and the data selectors already match
		// those in the temporary GDT.
		asm volatile(
			"lgdt %0"
			:
			: "m"(gdtr)
			: "memory"
		);

		asm volatile(
			"ltr %w0"
			:
			: "r"(gdt::TSS_SELECTOR)
			: "memory"
		);

		asm volatile(
			"lidt %0"
			:
			: "m"(idtr)
			: "memory"
		);

		// Our code, stack and descriptor tables now live
		// entirely in the higher half.
		write_cr3(kernel_cr3);

		// Verify the newly established environment.
		gdt::DescriptorTablePointer actual_gdt {};
		gdt::DescriptorTablePointer actual_idt {};

		uint16_t tr;

		asm volatile("sgdt %0" : "=m"(actual_gdt));
		asm volatile("sidt %0" : "=m"(actual_idt));
		asm volatile("str %0" : "=r"(tr));

		context->observed_id = apic::initial_id();
		context->gs_verified =
			context->observed_id == context->expected_id
			&& percpu::activate(context->index)
			&& percpu::current()->apic_id
				== context->observed_id;

		context->lock_probe_ok = true;

		if constexpr (config::RUN_SELF_TESTS) {
			// The BSP owns this lock throughout startup.
			// Never spin waiting for it.

			if (startup_probe_lock.try_lock()) {
				startup_probe_lock.unlock();

				context->lock_probe_ok = false;
			}
		}

		const uint64_t rsp = read_rsp();

		const bool valid =
			context->observed_id == context->expected_id
			&& read_cr3() == kernel_cr3
			&& actual_gdt.base == gdtr.base
			&& actual_gdt.limit == gdtr.limit
			&& actual_idt.base == idtr.base
			&& actual_idt.limit == idtr.limit
			&& tr == gdt::TSS_SELECTOR
			&& context->gs_verified
			&& context->lock_probe_ok
			&& rsp >= reinterpret_cast<uint64_t>(
				context->stack
			)
			&& rsp < stack_top(*context);

		bool irq_ready = valid;

		if (valid) {
			if (const char* error =
					apic::configure_ap(
						context->expected_id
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
		}

		if constexpr (config::RUN_SELF_TESTS) {
			context->memory_probe_ok =
				irq_ready && memory_probe(context->index);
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

		// Interruptible AP idle loop.
		for (;;) {
			asm volatile(
				"sti\n\t"
				"hlt"
				::: "memory", "cc"
			);
		}
	}

	const char* prepare_ap(uint32_t index) {

		if (startup_blocked) {
			return "Trampoline may be owned by an unconfirmed AP";
		}

		if (!trampoline.bootstrap_cr3 ||
			!index ||
			index >= processor_count ||
			ap_stage(index) != ApStage::Prepared) {

			return "Invalid AP selection";
		}

		if (selected_ap == index &&
			trampoline.parameters_ready) {
			return nullptr;
		}

		if (selected_ap &&
			ap_stage(selected_ap) != ApStage::Parked) {
			return "Previous AP has not parked";
		}

		trampoline.parameters_ready = false;

		const auto& context = *contexts[index];

		const TrampolineParameters params {
			static_cast<uint32_t>(
				trampoline.bootstrap_cr3
			),
			0,
			read_msr(0x277),
			stack_top(context),
			reinterpret_cast<uint64_t>(&context),
			trampoline.kernel_cr3,
			reinterpret_cast<uint64_t>(&ap_kernel_entry)
		};

		auto* destination = reinterpret_cast<void*>(
			trampoline.virtual_address
			+ trampoline.parameter_offset
		);

		memcpy(destination, &params, sizeof(params));

		if (memcmp(destination, &params, sizeof(params)) != 0) {
			return "Trampoline parameter verification failed";
		}

		selected_ap = index;
		trampoline.parameters_ready = true;

		return nullptr;
	}

	const char* prepare_paging() {
		if (!trampoline.physical ||
			trampoline.bootstrap_cr3) {
			return "Trampoline paging is not ready to prepare";
		}

		if (!ipi::initialise()) {
			return "Failed to initialise IPI subsystem";
		}

		if (!tlb::initialise()) {
			return "Failed to initialise TLB subsystem";
		}

		prepare_early_idt();


		// Allocate all permanent AP resources before
		// copying the kernel's paging root.
		for (uint32_t i = 1; i < processor_count; ++i) {
			if (contexts[i]) {
				return "AP context already allocated";
			}

			void* storage =
				memory::heap::allocate(sizeof(ApContext));

			if (!storage) {
				return "No memory for AP context";
			}

			contexts[i] = new (storage) ApContext {};

			contexts[i]->expected_id = processors[i].apic_id;
			contexts[i]->observed_id = UINT32_MAX;

			contexts[i]->index = i;

			if (!percpu::prepare(
					i,
					processors[i].apic_id
				)) {

				return "Failed to prepare per-CPU record";
			}

			prepare_context(*contexts[i]);
		}

		if (!memory::heap::reserve_available(
				2 * 1024 * 1024
			)) {
			return "No heap reserve for SMP";
		}

		if (const char* error = paging::create_ap_bootstrap(
				trampoline.physical,
				trampoline.bootstrap_cr3,
				trampoline.kernel_cr3
			)) {
			return error;
		}

		if (!trampoline.bootstrap_cr3 ||
			trampoline.bootstrap_cr3 > UINT32_MAX ||
			(trampoline.bootstrap_cr3 & 0xFFF)) {

			return "Invalid AP bootstrap CR3";
		}

		return prepare_ap(1);
	}

	const TrampolinePage* trampoline_page() {
		return trampoline.physical
			? &trampoline
			: nullptr;
	}

	static const char* start_ap_impl(
		uint32_t index,
		StartupReport& report
	) {

		if (const char* error = prepare_ap(index)) {
			return error;
		}

		auto* marker = reinterpret_cast<uint32_t*>(
			trampoline.virtual_address
			+ trampoline.marker_offset
		);

		auto read_marker = [&]() {
			return __atomic_load_n(
				marker,
				__ATOMIC_ACQUIRE
			);
		};

		auto finish = [&](const char* error) -> const char* {
			report.stage = ap_stage(index);
			report.marker = read_marker();

			if (report.stage == ApStage::Parked ||
				report.stage == ApStage::Failed) {

				report.observed_id =
					contexts[index]->observed_id;

				report.gs_verified =
					contexts[index]->gs_verified;

				report.lock_probe_ok =
					contexts[index]->lock_probe_ok;
				report.memory_probe_ok =
 			    	contexts[index]->memory_probe_ok;

                if (contexts[index]->lapic_error) {
                    return contexts[index]->lapic_error;
                }
			}

			return error;
		};

		const uint32_t destination =
			processors[index].apic_id;

		const auto vector = static_cast<uint8_t>(
			trampoline.physical >> 12
		);

		__atomic_store_n(
			marker,
			0u,
			__ATOMIC_RELEASE
		);

		// No shared page-table modifications once AP startup begins.
		paging::seal_mutations();
		
		// Do not allow trampoline reuse until the
		// selected AP has confirmed its startup.
		startup_blocked = true;

		// Phase 1: initialise the AP.
		if (const char* error = apic::send_init(
				destination
			)) {
			return finish(error);
		}

		// Allow the AP to enter its startup-wait state.
		if (wait_until(
				10'000'000ull,
				[] { return false; }
			) != WaitResult::Elapsed) {

			return finish("INIT delay failed");
		}

		// Phase 2: send the first SIPI.
		++report.sipis;

		if (const char* error = apic::send_startup(
				destination,
				vector
			)) {
			return finish(error);
		}

		// Wait for evidence of trampoline execution.
		const auto first = wait_until(
			200'000ull,
			[&] {
				return read_marker() != 0;
			}
		);

		if (first == WaitResult::ClockError) {
			return finish("First SIPI wait failed");
		}

		if constexpr (config::RUN_SELF_TESTS) {
			if (!memory_probe(0)) {
				kernel::panic("BSP allocator probe failed");
			}
		}

		// Only send a second SIPI if there is still
		// no evidence of the AP executing our code.
		if (first == WaitResult::Elapsed &&
			read_marker() == 0) {

			++report.sipis;

			if (const char* error = apic::send_startup(
					destination,
					vector
				)) {
				return finish(error);
			}
		}

		if constexpr (
			config::RUN_SELF_TESTS &&
			config::RUN_SMP_OUTPUT_TEST
		) {
			kernel::KLog(
				kernel::LogLevel::Debug,
				"BSP awaiting CPU %u",
				index
			);
		}

		// Phase 3: wait for permanent kernel entry.
		const auto final = wait_until(
			1'000'000'000ull,
			[&] {
				const auto stage = ap_stage(index);
				const auto value = read_marker();

				return stage == ApStage::Parked
					|| stage == ApStage::Failed
					|| value == 0x21544150
					|| value == 0x21335243;
			}
		);

		finish(nullptr);

		if (final == WaitResult::ClockError) {
			return "AP startup clock or polling limit failed";
		}

		if (report.stage != ApStage::Parked) {
			if (report.marker == 0x21544150) {
				return "AP PAT mismatch";
			}

			if (report.marker == 0x21335243) {
				return "Invalid AP bootstrap CR3";
			}

			if (report.stage == ApStage::Failed) {
				return "AP verification failed";
			}

			return "AP did not reach parked state before timeout";
		}

		if (report.observed_id != destination ||
			report.marker != 0x34364D4C) {

			return "Unexpected AP startup identity or marker";
		}

		// Startup verified. The BSP owns the inventory.
		processors[index].state = State::Online;

		// The AP no longer needs the trampoline.
		startup_blocked = false;

		return nullptr;
	}
	
	const char* start_ap(
		uint32_t index,
		StartupReport& report
	) {
		report = {};

		uint64_t flags;

		asm volatile(
			"pushfq; popq %0"
			: "=r"(flags)
			:
			: "memory"
		);

		if ((flags & (1ull << 9)) ||
			!(read_msr(0x1B) & (1ull << 8))) {

			return "AP startup requires BSP with interrupts disabled";
		}

		if constexpr (config::RUN_SELF_TESTS) {
			const auto free_before =
				memory::physical::free_pages();

			const auto mapped_before =
				memory::heap::mapped_bytes();

			MemoryProbe anchor {};

			if (!anchor.acquire(0xA11C000000000000ull)) {
				anchor.finish();

				kernel::panic("BSP allocator anchor failed");
			}

			const char* error;

			{
				// Only the dedicated startup probe lock is held.
				// Never hold allocator locks while waiting for an AP.
				kernel::sync::IrqSpinGuard guard(
					startup_probe_lock
				);

				error = start_ap_impl(index, report);
			}

			// If an AP might still be executing, leave its test
			// environment alone.
			if (report.sipis &&
				report.stage != ApStage::Parked &&
				report.stage != ApStage::Failed) {

				return error;
			}

			const bool intact = anchor.finish();

			if (!intact ||
				memory::physical::free_pages() != free_before ||
				memory::heap::mapped_bytes() != mapped_before ||
				(report.stage == ApStage::Parked &&
					!report.memory_probe_ok)) {

				kernel::panic("Cross-CPU allocator probe failed");
			}

			return error;
		}

		return start_ap_impl(index, report);
	}
	

}