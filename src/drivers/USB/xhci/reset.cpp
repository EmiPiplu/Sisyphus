#include "reset.hpp"
#include "registers.hpp"
#include "extended.hpp"

#include <kernel/log/log.hpp>
#include <kernel/time/clocksource.hpp>

namespace drivers::usb::xhci {

    namespace {

        using kernel::KLog;
        using kernel::LogLevel;

        namespace reg = registers;

        constexpr uint64_t MS = 1'000'000ull;
        constexpr uint64_t MAX_POLLS = 100'000'000ull;

        ResetResult results[MAX_CONTROLLERS] {};

        bool attempted = false;

        bool read_valid(
            const Controller& c,
            uint32_t offset,
            uint32_t& value
        ) {
            return reg::read32(c, offset, value)
                && value != UINT32_MAX;
        }

        bool wait_bits(
            const Controller& c,
            uint32_t offset,
            uint32_t mask,
            uint32_t expected,
            uint64_t timeout_ns,
            uint32_t& last
        ) {
            if (!kernel::time::healthy()) {
                return false;
            }

            const uint64_t start =
                kernel::time::monotonic_ns();

            for (
                uint64_t i = 0;
                i < MAX_POLLS;
                ++i
            ) {
                if (!read_valid(c, offset, last)) {
                    return false;
                }

                if ((last & mask) == expected) {
                    return true;
                }

                if (
                    kernel::time::monotonic_ns() - start
                        >= timeout_ns

                    || !kernel::time::healthy()
                ) {
                    return false;
                }

                asm volatile(
                    "pause" ::: "memory"
                );
            }

            return false;
        }

        bool delay(uint64_t ns) {
            if (!kernel::time::healthy()) {
                return false;
            }

            const uint64_t start =
                kernel::time::monotonic_ns();

            for (
                uint64_t i = 0;
                i < MAX_POLLS;
                ++i
            ) {
                const uint64_t now =
                    kernel::time::monotonic_ns();

                if (!kernel::time::healthy()) {
                    return false;
                }

                if (now - start >= ns) {
                    return true;
                }

                asm volatile(
                    "pause" ::: "memory"
                );
            }

            return false;
        }

        bool owns_controller(
            const Controller& c,
            const ExtendedCapabilities& e
        ) {
            if (!e.valid) {
                return false;
            }

            if (e.ownership == Ownership::NotRequired) {
                return e.legacy_offset == 0;
            }

            if (
                e.ownership != Ownership::Acquired
                || e.legacy_offset == 0
            ) {
                return false;
            }

            uint32_t support;
            uint32_t control;

            return read_valid(
                    c,
                    e.legacy_offset,
                    support
                )

                && read_valid(
                    c,
                    e.legacy_offset + 4,
                    control
                )

                && (support & 0xffu) == 1u

                && (support & 0x01010000u)
                    == 0x01000000u

                && (control & 0x0000e011u) == 0;
        }

        bool usb2_resets_clear(
            const Controller& c,
            const ExtendedCapabilities& e
        ) {
            for (
                unsigned port = 1;
                port <= c.max_ports;
                ++port
            ) {
                const unsigned index =
                    e.port_protocol[port];

                if (
                    !index
                    || index > e.protocol_count
                ) {
                    return false;
                }

                const auto& protocol =
                    e.protocols[index - 1];

                // Our initial driver understands
                // USB 2 and USB 3 protocols.

                if (protocol.name != 0x20425355u) {
                    return false;
                }

                if (protocol.major == 3) {
                    continue;
                }

                if (protocol.major != 2) {
                    return false;
                }

                const uint32_t offset =
                    reg::operational(
                        c,
                        reg::PORT_BASE
                            + (port - 1)
                            * reg::PORT_STRIDE
                    );

                uint32_t value;

                if (
                    !read_valid(c, offset, value)
                    || (value & reg::PORT_RESET)
                ) {
                    KLog(
                        LogLevel::Warn,
                        "  Cannot verify USB2 port %u reset state",
                        port
                    );

                    return false;
                }
            }

            return true;
        }

        const char* reset_one(
            const Controller& c,
            const ExtendedCapabilities& e,
            ResetResult& result
        ) {
            result.state = ResetState::Skipped;

            if (!owns_controller(c, e)) {
                return "ownership not established";
            }

            if (
                !e.protocol_count
                || e.classified_ports != c.max_ports
            ) {
                return "incomplete port inventory";
            }

            if (!kernel::time::healthy()) {
                return "no healthy reset clock";
            }

            const uint32_t cmd_offset =
                reg::operational(c, reg::USBCMD);

            const uint32_t sts_offset =
                reg::operational(c, reg::USBSTS);

            result.state = ResetState::Failed;

            // The controller must accept register
            // writes before we attempt anything.

            if (!wait_bits(
                    c,
                    sts_offset,
                    reg::STS_CNR,
                    0,
                    1000 * MS,
                    result.usb_status
                )) {
                return "initial CNR did not clear";
            }

            if (!read_valid(
                    c,
                    cmd_offset,
                    result.usb_command
                )) {
                return "USBCMD inaccessible";
            }

            KLog(
                LogLevel::Info,
                "  Before: USBCMD=%08x USBSTS=%08x",
                unsigned(result.usb_command),
                unsigned(result.usb_status)
            );

            // Do not interfere with an existing
            // reset or state save/restore operation.

            if (
                (result.usb_command & reg::CMD_ASYNC)

                || (
                    result.usb_status
                    & (reg::STS_SSS | reg::STS_RSS)
                )
            ) {
                return "controller operation already in progress";
            }

            // Initially require explicit permission
            // to stop a running controller.

            if (
                (
                    !(result.usb_status & reg::STS_HALTED)

                    || (result.usb_command & reg::CMD_RUN)
                )
            ) {
                result.state = ResetState::Skipped;

                return "running controller; halt not enabled";
            }

            if (
                (result.usb_command & reg::CMD_RUN)

                && !usb2_resets_clear(c, e)
            ) {
                return "running halt preflight failed";
            }

            // Clear R/S, suppress event interrupts,
            // host system error interrupts and
            // microframe wrap events.
            //
            // Preserve unrelated command fields.

            const uint32_t stopped_command =
                result.usb_command
                    & ~(
                        reg::CMD_RUN
                        | reg::CMD_EVENTS
                    );

            if (
                stopped_command != result.usb_command

                && !reg::write32(
                    c,
                    cmd_offset,
                    stopped_command
                )
            ) {
                return "halt command write failed";
            }

            // Wait until hardware confirms the halt.

            if (!wait_bits(
                    c,
                    sts_offset,
                    reg::STS_HALTED,
                    reg::STS_HALTED,
                    100 * MS,
                    result.usb_status
                )) {
                return "controller halt timeout";
            }

            if (
                !read_valid(
                    c,
                    cmd_offset,
                    result.usb_command
                )

                || (
                    result.usb_command
                    & (
                        reg::CMD_RUN
                        | reg::CMD_EVENTS
                        | reg::CMD_ASYNC
                    )
                )

                || (
                    result.usb_status
                    & (
                        reg::STS_CNR
                        | reg::STS_SSS
                        | reg::STS_RSS
                    )
                )
            ) {
                return "halt verification failed";
            }

            KLog(
                LogLevel::Ok,
                "  Controller halted; events disabled"
            );

            // The controller is halted.
            // It is now permitted to assert HCRST.

            if (!reg::write32(
                    c,
                    cmd_offset,
                    result.usb_command | reg::CMD_RESET
                )) {
                return "reset command write failed";
            }

            // Some Intel controllers require a quiet
            // interval immediately after HCRST.
            //
            // Do not access any xHC registers
            // during this interval.

            if (!delay(MS)) {
                return "post-reset quiet interval failed";
            }

            // Wait for hardware to clear HCRST.

            if (!wait_bits(
                    c,
                    cmd_offset,
                    reg::CMD_RESET,
                    0,
                    10'000 * MS,
                    result.usb_command
                )) {
                return "HCRST did not clear";
            }

            KLog(
                LogLevel::Ok,
                "  HCRST cleared"
            );

            // Reset completion and readiness are
            // separate conditions.

            if (!wait_bits(
                    c,
                    sts_offset,
                    reg::STS_CNR,
                    0,
                    10'000 * MS,
                    result.usb_status
                )) {
                return "post-reset CNR did not clear";
            }

            // Capture fresh operational register values.

            if (
                !read_valid(
                    c,
                    cmd_offset,
                    result.usb_command
                )

                || !read_valid(
                    c,
                    sts_offset,
                    result.usb_status
                )
            ) {
                return "post-reset registers inaccessible";
            }

            // Ensure the controller remains halted,
            // has no active reset/save/restore operation
            // and reports no serious hardware error.

            if (
                !(result.usb_status & reg::STS_HALTED)

                || (
                    result.usb_status
                    & (
                        reg::STS_CNR
                        | reg::STS_HSE
                        | reg::STS_HCE
                        | reg::STS_SSS
                        | reg::STS_RSS
                    )
                )

                || (
                    result.usb_command
                    & (
                        reg::CMD_RUN
                        | reg::CMD_EVENTS
                        | reg::CMD_ASYNC
                    )
                )
            ) {
                return "unexpected post-reset command/status";
            }

            // Our initial DMA implementation
            // will use 4 KiB pages.

            if (
                !read_valid(
                    c,
                    reg::operational(c, reg::PAGESIZE),
                    result.page_size_mask
                )

                || !(result.page_size_mask & 1u)
            ) {
                return "4 KiB page size unsupported";
            }

            // MaxSlotsEn should be zero after reset.
            // We have not configured any device slots.

            if (
                !read_valid(
                    c,
                    reg::operational(c, reg::CONFIG),
                    result.config
                )

                || (result.config & 0xffu)
            ) {
                return "unexpected enabled slots after reset";
            }

            if (!owns_controller(c, e)) {
                return "ownership lost during reset";
            }

            result.state = ResetState::Ready;

            return nullptr;
        }

    }

    void reset_discovered_controllers() {
        if (attempted) {
            return;
        }

        attempted = true;

        unsigned ready = 0;

        for (
            unsigned i = 0;
            i < count() && i < MAX_CONTROLLERS;
            ++i
        ) {
            const auto* c = controller_at(i);
            const auto* e = extended_at(i);

            auto& result = results[i];

            if (!c || !e) {
                result.state = ResetState::Skipped;
                result.detail =
                    "missing controller inventory";

                continue;
            }

            const auto& a =
                c->function.address;

            KLog(
                LogLevel::Info,
                "xHCI %04x:%02x:%02x.%u reset",
                unsigned(a.segment),
                unsigned(a.bus),
                unsigned(a.device),
                unsigned(a.function)
            );

            result.detail =
                reset_one(
                    *c,
                    *e,
                    result
                );

            if (result.state == ResetState::Ready) {

                ++ready;

                KLog(
                    LogLevel::Info,
                    "  After: USBCMD=%08x USBSTS=%08x PAGESIZE=%04x CONFIG=%08x",
                    unsigned(result.usb_command),
                    unsigned(result.usb_status),
                    unsigned(result.page_size_mask & 0xffffu),
                    unsigned(result.config)
                );

                KLog(
                    LogLevel::Ok,
                    "  Reset complete; halted and ready"
                );

            } else {

                KLog(
                    LogLevel::Warn,
                    "  %s: %s",
                    result.state == ResetState::Skipped
                        ? "Skipped"
                        : "Failed",
                    result.detail
                );

                if (result.state == ResetState::Failed) {
                    KLog(
                        LogLevel::Info,
                        "  Last captured USBCMD=%08x USBSTS=%08x",
                        unsigned(result.usb_command),
                        unsigned(result.usb_status)
                    );
                }
            }
        }

        KLog(
            ready == count()
                ? LogLevel::Ok
                : LogLevel::Warn,
            "xHCI reset: %u/%u controllers ready",
            ready,
            unsigned(count())
        );
    }

    const ResetResult* reset_at(
        unsigned index
    ) {
        return
            attempted
            && index < count()
            && index < MAX_CONTROLLERS

            ? &results[index]
            : nullptr;
    }

}