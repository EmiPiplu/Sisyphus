#include "lifecycle.hpp"

#include "controller.hpp"
#include "admin.hpp"
#include "identify.hpp"
#include "io_queue.hpp"

#include <stdint.h>

#include <kernel/log/log.hpp>
#include <kernel/time/clocksource.hpp>

namespace drivers::nvme {

    static constexpr uint32_t GATE_CLOSED =
        1u << 31;

    static constexpr uint32_t ACTIVE_MASK =
        GATE_CLOSED - 1u;

    static constexpr uint64_t DRAIN_TIMEOUT_NS =
        5000000000ull;

    static constexpr uint32_t CC_OFFSET = 0x14;
    static constexpr uint32_t CSTS_OFFSET = 0x1C;

    static constexpr uint32_t CC_EN =
        1u << 0;

    static constexpr uint32_t CC_SHN_MASK =
        3u << 14;

    static constexpr uint32_t CC_SHN_NORMAL =
        1u << 14;

    static constexpr uint32_t CSTS_RDY =
        1u << 0;

    static constexpr uint32_t CSTS_CFS =
        1u << 1;

    static constexpr uint32_t CSTS_SHST_MASK =
        3u << 2;

    static constexpr uint32_t CSTS_SHST_COMPLETE =
        2u << 2;

    static constinit uint32_t gate = 0;

    static constinit bool shutdown_busy = false;

    static constinit bool shutdown_requested[
        MAX_CONTROLLERS
    ] {};

    static constinit bool shutdown_completed[
        MAX_CONTROLLERS
    ] {};

    CommandGuard::CommandGuard() {
        uint32_t current = __atomic_load_n(
            &gate,
            __ATOMIC_ACQUIRE
        );

        for (;;) {
            if (current & GATE_CLOSED) {
                return;
            }

            if ((current & ACTIVE_MASK) == ACTIVE_MASK) {
                return;
            }

            if (__atomic_compare_exchange_n(
                    &gate,
                    &current,
                    current + 1u,
                    false,
                    __ATOMIC_ACQ_REL,
                    __ATOMIC_ACQUIRE
                )) {

                entered_ = true;

                return;
            }
        }
    }

    CommandGuard::~CommandGuard() {
        if (entered_) {
            __atomic_fetch_sub(
                &gate,
                1u,
                __ATOMIC_ACQ_REL
            );
        }
    }

    bool shutdown_admin_allowed() {
        return __atomic_load_n(
                   &shutdown_busy,
                   __ATOMIC_ACQUIRE
               ) &&
               __atomic_load_n(
                   &gate,
                   __ATOMIC_ACQUIRE
               ) == GATE_CLOSED;
    }

    static bool drain_commands() {
        __atomic_fetch_or(
            &gate,
            GATE_CLOSED,
            __ATOMIC_ACQ_REL
        );

        const uint64_t start =
            kernel::time::monotonic_ns();

        for (;;) {
            const uint32_t active =
                __atomic_load_n(
                    &gate,
                    __ATOMIC_ACQUIRE
                ) & ACTIVE_MASK;

            if (active == 0) {
                return true;
            }

            const uint64_t now =
                kernel::time::monotonic_ns();

            if (!kernel::time::healthy() ||
                now - start >= DRAIN_TIMEOUT_NS) {

                return false;
            }

            asm volatile("pause" ::: "memory");
        }
    }

    static volatile uint32_t* register32(
        const Controller& controller,
        uint32_t offset
    ) {
        return reinterpret_cast<volatile uint32_t*>(
            controller.mmio_virtual + offset
        );
    }

    static uint64_t shutdown_timeout_ns(
        uint32_t index
    ) {
        const ControllerIdentity* identity =
            identity_at(index);

        uint64_t timeout = 5000000000ull;

        if (identity != nullptr) {
            const uint64_t reported =
                uint64_t(identity->rtd3e_us) * 1000ull;

            const uint64_t requested =
                reported + 1000000000ull;

            if (requested > timeout) {
                timeout = requested;
            }
        }

        return timeout;
    }

    static bool wait_for_shutdown(
        uint32_t index,
        const Controller& controller
    ) {
        const uint64_t timeout =
            shutdown_timeout_ns(index);

        const uint64_t start =
            kernel::time::monotonic_ns();

        for (;;) {
            const uint32_t status =
                *register32(controller, CSTS_OFFSET);

            if (status == UINT32_MAX ||
                (status & CSTS_CFS)) {

                kernel::KLog(
                    kernel::LogLevel::Error,
                    "NVMe %u: shutdown controller fault",
                    index
                );

                return false;
            }

            if ((status & CSTS_SHST_MASK) ==
                CSTS_SHST_COMPLETE) {

                shutdown_completed[index] = true;

                kernel::KLog(
                    kernel::LogLevel::Ok,
                    "NVMe %u: normal shutdown complete",
                    index
                );

                return true;
            }

            const uint64_t now =
                kernel::time::monotonic_ns();

            if (!kernel::time::healthy() ||
                now - start >= timeout) {

                kernel::KLog(
                    kernel::LogLevel::Error,
                    "NVMe %u: shutdown timeout; CSTS=%08x",
                    index,
                    status
                );

                return false;
            }

            asm volatile("pause" ::: "memory");
        }
    }

    static bool shutdown_controller(
        uint32_t index
    ) {
        if (shutdown_completed[index]) {
            return true;
        }

        const Controller* controller =
            controller_at(index);

        const AdminQueue* admin =
            admin_at(index);

        if (controller == nullptr ||
            admin == nullptr ||
            admin->state != AdminState::Ready ||
            controller->mmio_virtual == 0) {

            kernel::KLog(
                kernel::LogLevel::Error,
                "NVMe %u: controller ownership uncertain",
                index
            );

            return false;
        }

        // A previous attempt may have timed out
        // while the controller was still shutting down.
        if (shutdown_requested[index]) {
            return wait_for_shutdown(
                index,
                *controller
            );
        }

        const uint32_t configuration =
            *register32(*controller, CC_OFFSET);

        const uint32_t status =
            *register32(*controller, CSTS_OFFSET);

        if (configuration == UINT32_MAX ||
            status == UINT32_MAX ||
            !(configuration & CC_EN) ||
            !(status & CSTS_RDY) ||
            (status & CSTS_CFS) ||
            (configuration & CC_SHN_MASK) ||
            (status & CSTS_SHST_MASK)) {

            kernel::KLog(
                kernel::LogLevel::Error,
                "NVMe %u: unexpected shutdown state; "
                "CC=%08x CSTS=%08x",
                index,
                configuration,
                status
            );

            return false;
        }

        if (!delete_io_queues(index)) {
            return false;
        }

        kernel::KLog(
            kernel::LogLevel::Info,
            "NVMe %u: requesting normal shutdown",
            index
        );

        const uint32_t shutdown_configuration =
            (configuration & ~CC_SHN_MASK) |
            CC_SHN_NORMAL;

        shutdown_requested[index] = true;

        asm volatile("mfence" ::: "memory");

        *register32(
            *controller,
            CC_OFFSET
        ) = shutdown_configuration;

        return wait_for_shutdown(
            index,
            *controller
        );
    }

    static bool perform_shutdown() {
        if (!drain_commands()) {
            kernel::KLog(
                kernel::LogLevel::Error,
                "NVMe: failed to drain active commands"
            );

            return false;
        }

        uint32_t owned = 0;
        uint32_t stopped = 0;

        for (uint32_t index = 0;
             index < count() && index < MAX_CONTROLLERS;
             ++index) {

            const AdminQueue* admin =
                admin_at(index);

            if (admin == nullptr ||
                admin->state == AdminState::NotAttempted ||
                admin->state == AdminState::Failed) {

                continue;
            }

            ++owned;

            if (shutdown_controller(index)) {
                ++stopped;
            }
        }

        kernel::KLog(
            stopped == owned
                ? kernel::LogLevel::Ok
                : kernel::LogLevel::Error,
            "NVMe shutdown: %u/%u controllers complete",
            stopped,
            owned
        );

        return stopped == owned;
    }

    bool shutdown_all() {
        if (__atomic_exchange_n(
                &shutdown_busy,
                true,
                __ATOMIC_ACQ_REL
            )) {

            return false;
        }

        const bool success = perform_shutdown();

        __atomic_store_n(
            &shutdown_busy,
            false,
            __ATOMIC_RELEASE
        );

        return success;
    }

}