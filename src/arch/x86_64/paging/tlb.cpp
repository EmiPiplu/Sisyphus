#include <arch/x86_64/interrupts/vectors.hpp>
#include "tlb.hpp"
#include <arch/x86_64/interrupts/ipi.hpp>
#include <arch/x86_64/interrupts/apic.hpp>
#include <arch/x86_64/interrupts/interrupts.hpp>
#include <arch/x86_64/cpu/percpu.hpp>
#include <arch/x86_64/smp/smp.hpp>
#include <arch/x86_64/interrupts/interrupt_guard.hpp>
#include <arch/x86_64/cpu/registers.hpp>
#include "paging.hpp"

namespace x86_64::tlb {


    enum class Operation : uint8_t {
        Page,
        Full,
        ReadProbe
    };

    struct alignas(64) Mailbox {
        uint64_t request = 0;
        uint64_t completed = 0;

        Operation operation = Operation::Page;

        uint64_t address = 0;
        uint64_t root = 0;

        uint64_t value = 0;

        bool ok = false;
    };

	static Mailbox boxes[smp::MAX_PROCESSORS] {};

	static bool installed = false;
	static bool failed = false;
	static bool polling_enabled = false;

	static constexpr uint32_t WAIT_LIMIT =
		50'000'000;
    void invalidate_local(
        uint64_t address,
        bool full
    ) {
        if (!full) {
            asm volatile(
                "invlpg (%0)"
                :
                : "r"(address)
                : "memory"
            );

            return;
        }

        const uint64_t cr3 = read_cr3();
        const uint64_t cr4 = read_cr4();

        constexpr uint64_t PGE = 1ull << 7;

        if (cr4 & PGE) {
            write_cr4(cr4 & ~PGE);
        }

        write_cr3(cr3);

        if (cr4 & PGE) {
            write_cr4(cr4);
        }
    }
    static bool begin(uint8_t vector) {
        return vector == vectors::IPI_TLB &&
            apic::in_service(vector);
    }

    static void service_pending(
		bool from_interrupt
	) {
		const auto* cpu = percpu::current();

		if (cpu->index >= smp::MAX_PROCESSORS) {
			if (from_interrupt) {
				apic::end_of_interrupt();
			}

			return;
		}

		auto& box = boxes[cpu->index];

		const uint64_t sequence =
			__atomic_load_n(
				&box.request,
				__ATOMIC_ACQUIRE
			);

		const uint64_t completed =
			__atomic_load_n(
				&box.completed,
				__ATOMIC_RELAXED
			);

		if (sequence == completed) {
			if (from_interrupt) {
				apic::end_of_interrupt();
			}

			return;
		}

		// Diagnostic memory reads must only execute
		// through the normal interrupt handler.
		if (!from_interrupt &&
			box.operation == Operation::ReadProbe) {
			return;
		}

		box.ok = false;

		constexpr uint64_t LA57 = 1ull << 12;
		constexpr uint64_t PCIDE = 1ull << 17;

		if (read_cr3() == box.root &&
			!(read_cr4() & (LA57 | PCIDE))) {

			switch (box.operation) {
				case Operation::Page:
					invalidate_local(
						box.address,
						false
					);

					box.ok = true;
					break;

				case Operation::Full:
					invalidate_local(
						box.address,
						true
					);

					box.ok = true;
					break;

				case Operation::ReadProbe:
					if (box.address ==
						paging::KERNEL_DYNAMIC_BASE) {

						box.value =
							*reinterpret_cast<
								const volatile uint64_t*
							>(box.address);

						box.ok = true;
					}

					break;
			}
		}

		if (from_interrupt) {
			if (!apic::end_of_interrupt() ||
				apic::in_service(vectors::IPI_TLB)) {
				return;
			}
		}

		asm volatile("mfence" ::: "memory");

		__atomic_store_n(
			&box.completed,
			sequence,
			__ATOMIC_RELEASE
		);
	}

	static void handler(
		const ExceptionFrame&
	) {
		service_pending(true);
	}
	
    bool initialise() {
        if (installed) {
            return false;
        }

        installed = interrupts::install(
            vectors::IPI_TLB,
            handler,
            {
                begin,
                nullptr
            }
        );

        return installed;
    }

	bool available() {
		return installed
			&& !__atomic_load_n(
				&failed,
				__ATOMIC_ACQUIRE
			)
			&& ipi::ready();
	}

	bool enable_polling() {
		if (!(read_msr(0x1B) & (1ull << 8)) ||
			!available()) {
			return false;
		}

		__atomic_store_n(
			&polling_enabled,
			true,
			__ATOMIC_RELEASE
		);

		return true;
	}

	void poll_pending() {
		if (!__atomic_load_n(
			&polling_enabled,
			__ATOMIC_ACQUIRE
		)) {
			return;
		}

		InterruptGuard guard;

		service_pending(false);
	}
    
	static bool sender_valid() {
		uint64_t flags;

		asm volatile(
			"pushfq; popq %0"
			: "=r"(flags)
			:
			: "memory"
		);

		if (flags & (1ull << 9)) {
			return false;
		}

		if (read_cr4() &
			((1ull << 12) | (1ull << 17))) {
			return false;
		}

		if (!ipi::ready()) {
			return false;
		}

		const auto* cpu = percpu::current();

		if (cpu->index >= smp::count() ||
			cpu->index >= smp::MAX_PROCESSORS) {
			return false;
		}

		return cpu->index == 0 ||
			smp::ap_stage(cpu->index) ==
				smp::ApStage::Parked;
	}

	static const char* fail(
		const char* error
	) {
		__atomic_store_n(
			&failed,
			true,
			__ATOMIC_RELEASE
		);

		return error;
	}

    static const char* call(
		uint32_t index,
		Operation operation,
		uint64_t address,
		uint64_t* value = nullptr
	) {
		if (!sender_valid() || !available()) {
			return "TLB sender not ready";
		}

		if (index >= smp::count() ||
			index >= smp::MAX_PROCESSORS ||
			index == percpu::current()->index) {

			return "Invalid TLB target";
		}

		const auto* cpu =
			smp::processor_at(index);

		if (!cpu ||
			(index != 0 &&
			smp::ap_stage(index) !=
				smp::ApStage::Parked)) {

			return "TLB target not online";
		}

		auto& box = boxes[index];

		const uint64_t previous =
			__atomic_load_n(
				&box.request,
				__ATOMIC_RELAXED
			);

		if (previous == UINT64_MAX ||
			__atomic_load_n(
				&box.completed,
				__ATOMIC_ACQUIRE
			) != previous) {

			return fail(
				"TLB mailbox busy or exhausted"
			);
		}

		const uint64_t sequence = previous + 1;

		box.operation = operation;
		box.address = address;
		box.root = read_cr3();

		__atomic_store_n(
			&box.request,
			sequence,
			__ATOMIC_RELEASE
		);

		if (const char* error =
			apic::send_fixed(
				cpu->apic_id,
				vectors::IPI_TLB
			)) {

			return fail(error);
		}

		for (uint32_t i = 0;
			i < WAIT_LIMIT;
			++i) {

			if (__atomic_load_n(
				&box.completed,
				__ATOMIC_ACQUIRE
			) == sequence) {

				if (!box.ok) {
					return fail(
						"Remote TLB operation rejected"
					);
				}

				if (value) {
					*value = box.value;
				}

				return nullptr;
			}

			asm volatile("pause" ::: "memory");
		}

		return fail(
			"TLB acknowledgement timeout"
		);
	}

    const char* shootdown(
		uint64_t address,
		bool full
	) {
		if (!sender_valid() || !available()) {
			return "TLB shootdown unavailable";
		}

		const uint32_t self =
			percpu::current()->index;

		const Operation operation =
			full
				? Operation::Full
				: Operation::Page;

		for (uint32_t i = 0;
			i < smp::count();
			++i) {

			if (i == self) {
				continue;
			}

			if (const char* error =
				call(i, operation, address)) {

				return error;
			}
		}

		return nullptr;
	}

    const char* read_probe(
        uint32_t index,
        uint64_t& value
    ) {
        return call(
            index,
            Operation::ReadProbe,
            paging::KERNEL_DYNAMIC_BASE,
            &value
        );
    }

}