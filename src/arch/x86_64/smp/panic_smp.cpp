#include "panic_smp.hpp"
#include <arch/x86_64/interrupts/apic.hpp>
#include "smp.hpp"

namespace x86_64::panic_smp {

    struct alignas(64) Slot {
        uint32_t apic_id;
        bool ready;
        bool stopped;
        bool targeted;
    };

    static Slot slots[smp::MAX_PROCESSORS] {};
    static uint64_t owner = 0;

    static uint64_t current_token() {
        return uint64_t(apic::initial_id()) + 1;
    }

    static bool registered(const Slot& slot) {
        return __atomic_load_n(&slot.ready, __ATOMIC_SEQ_CST);
    }

    static bool stopped(const Slot& slot) {
        return __atomic_load_n(&slot.stopped, __ATOMIC_ACQUIRE);
    }

    bool register_cpu(uint32_t index, uint32_t apic_id) {
        if (index >= smp::MAX_PROCESSORS ||
            apic_id != apic::initial_id() ||
            registered(slots[index])) {
            return false;
        }

        auto& slot = slots[index];
        slot.apic_id = apic_id;

        // Publish before checking owner. Either the panic owner
        // sees this CPU, or this CPU observes the active panic.
        __atomic_store_n(&slot.ready, true, __ATOMIC_SEQ_CST);

        if (__atomic_load_n(&owner, __ATOMIC_SEQ_CST)) {
            stop_current();
        }

        return true;
    }

    bool claim() {
        uint64_t expected = 0;

        return __atomic_compare_exchange_n(
            &owner, &expected, current_token(), false,
            __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST
        );
    }

    [[noreturn]]
    void stop_current() {
        asm volatile(
            "cli; cld; sfence; mfence"
            ::: "memory", "cc"
        );

        const uint32_t id = apic::initial_id();

        for (auto& slot : slots) {
            if (registered(slot) && slot.apic_id == id) {
                __atomic_store_n(
                    &slot.stopped, true, __ATOMIC_RELEASE
                );
                break;
            }
        }

        // Never release interrupted locks or return to their owners.
        for (;;) {
            asm volatile("cli; hlt" ::: "memory");
        }
    }

    bool handle_nmi() {
        const uint64_t active =
            __atomic_load_n(&owner, __ATOMIC_SEQ_CST);

        if (!active) {
            return false;
        }

        if (active == current_token()) {
            return true;
        }

        stop_current();
    }

    StopReport stop_others() {
        StopReport report {};
        report.owner_apic_id = apic::initial_id();

        for (auto& slot : slots) {
            if (!registered(slot) ||
                slot.apic_id == report.owner_apic_id) {
                continue;
            }

            // Only the panic owner accesses this field.
            slot.targeted = true;
            ++report.expected;

            if (!stopped(slot) && apic::send_nmi(slot.apic_id)) {
                ++report.send_errors;
            }
        }

        // A bounded shared polling budget, not a clock timeout.
        uint32_t budget = 5'000'000;

        for (auto& slot : slots) {
            if (!slot.targeted) {
                continue;
            }

            while (!stopped(slot) && budget) {
                --budget;
                asm volatile("pause" ::: "memory");
            }
        }

        for (const auto& slot : slots) {
            if (slot.targeted && stopped(slot)) {
                ++report.acknowledged;
            }
        }

        return report;
    }

}