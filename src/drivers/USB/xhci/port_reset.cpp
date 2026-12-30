#include "port_reset.hpp"

#include <kernel/log/log.hpp>
#include <kernel/time/clocksource.hpp>

namespace drivers::usb::xhci {

    namespace {

        namespace reg = registers;
        namespace time = kernel::time;

        using kernel::KLog;
        using kernel::LogLevel;

        constexpr uint64_t MS = 1'000'000ull;

        constexpr uint64_t DEBOUNCE_NS =
            100 * MS;

        constexpr uint64_t TIMEOUT_NS =
            500 * MS;

        constexpr uint64_t RECOVERY_NS =
            10 * MS;

        constexpr uint32_t CSC = 1u << 17;
        constexpr uint32_t OCC = 1u << 20;
        constexpr uint32_t PRC = 1u << 21;

        constexpr uint32_t PRESERVE =
              (0xfu << 5)   // PLS; LWS remains zero.
            | (1u << 9)     // Port power.
            | (3u << 14)    // Indicator control.
            | (7u << 25);   // Wake enables.

        bool enabled_in_u0(const PortStatus& s) {
            return s.connected()
                && s.powered()
                && !s.overcurrent()
                && !s.resetting()
                && s.enabled()
                && s.link_state() == 0
                && s.speed_id() != 0;
        }

        bool reset_candidate(const PortStatus& s) {
            return s.connected()
                && s.powered()
                && !s.overcurrent()
                && !s.resetting()
                && !s.enabled()
                && s.link_state() == 7;
        }

        void fail_port(
            unsigned index,
            unsigned port,
            PortReset& reset,
            const PortStatus& s,
            const char* reason
        ) {
            reset.phase = PortPhase::Failed;

            KLog(
                LogLevel::Warn,
                "xHCI %u P%u: %s SC=%08x",
                index,
                port,
                reason,
                s.raw
            );
        }

    }

    const char* service_usb2_port(
        unsigned index,
        const Controller& c,
        unsigned port,
        const SupportedProtocol& protocol,
        const PortStatus& s,
        PortReset& reset
    ) {
        // USB3 has a different reset and link
        // initialisation procedure.
        if (protocol.major != 2) {
            return nullptr;
        }

        if (!time::healthy()) {
            return "port reset clock unhealthy";
        }

        const uint64_t now =
            time::monotonic_ns();

        // Never attempt to reset a port experiencing
        // an overcurrent condition.
        if (s.overcurrent() || (s.changes() & OCC)) {
            if (reset.phase != PortPhase::Failed) {
                fail_port(
                    index,
                    port,
                    reset,
                    s,
                    "overcurrent"
                );
            }

            return nullptr;
        }

        // Disconnection or loss of power invalidates
        // everything we knew about this connection.
        if (!s.connected() || !s.powered()) {
            reset = {};
            return nullptr;
        }

        // Even if CCS is still set, a connection
        // change may represent a rapid disconnect
        // followed by a reconnect.
        if (s.changes() & CSC) {
            reset = {};
        }

        switch (reset.phase) {

        case PortPhase::Detached:
            reset.phase = PortPhase::Debouncing;
            reset.since = now;

            return nullptr;

        case PortPhase::Debouncing: {
            // Do not interfere with a reset already
            // in progress.
            if (s.resetting()) {
                reset.since = now;
                return nullptr;
            }

            if (now - reset.since < DEBOUNCE_NS) {
                return nullptr;
            }

            // A port may already be electrically
            // enabled. Do not unnecessarily reset it.
            if (enabled_in_u0(s)) {
                reset.phase = PortPhase::Recovering;
                reset.since = now;

                return nullptr;
            }

            if (!reset_candidate(s)) {
                fail_port(
                    index,
                    port,
                    reset,
                    s,
                    "unexpected USB2 link state"
                );

                return nullptr;
            }

            // Wait for another poll after processing
            // any existing change flags.
            if (s.changes() != 0) {
                return nullptr;
            }

            // Re-read PORTSC immediately before
            // issuing the reset.
            PortStatus fresh{};

            if (!read_port_status(c, port, fresh)) {
                return "port reset read failed";
            }

            if (
                fresh.changes()
                || !reset_candidate(fresh)
            ) {
                reset.since = now;
                return nullptr;
            }

            const uint32_t offset =
                reg::operational(
                    c,
                    reg::PORT_BASE
                        + (port - 1) * reg::PORT_STRIDE
                );

            const uint32_t value =
                (fresh.raw & PRESERVE)
                | reg::PORT_RESET;

            if (!reg::write32(c, offset, value)) {
                return "port reset write failed";
            }

            reset.phase = PortPhase::Resetting;

            reset.since =
                time::monotonic_ns();

            KLog(
                LogLevel::Info,
                "xHCI %u P%u: USB2 reset requested",
                index,
                port
            );

            return nullptr;
        }

        case PortPhase::Resetting:
            if (!s.resetting() && (s.changes() & PRC)) {

                if (!enabled_in_u0(s)) {
                    fail_port(
                        index,
                        port,
                        reset,
                        s,
                        "USB2 reset unsuccessful"
                    );

                    return nullptr;
                }

                reset.phase = PortPhase::Recovering;
				reset.since = now;
				reset.verified_reset = true;

                KLog(
                    LogLevel::Ok,
                    "xHCI %u P%u: USB2 reset complete; SID=%u",
                    index,
                    port,
                    s.speed_id()
                );

            } else if (now - reset.since >= TIMEOUT_NS) {

                fail_port(
                    index,
                    port,
                    reset,
                    s,
                    "USB2 reset timeout"
                );

            }

            return nullptr;

        case PortPhase::Recovering:
            if (!enabled_in_u0(s)) {

                fail_port(
                    index,
                    port,
                    reset,
                    s,
                    "USB2 link lost during recovery"
                );

            } else if (now - reset.since >= RECOVERY_NS) {

                reset.phase = PortPhase::Ready;

                KLog(
                    LogLevel::Ok,
                    "xHCI %u P%u: USB2 port ready; SID=%u",
                    index,
                    port,
                    s.speed_id()
                );

            }

            return nullptr;

        case PortPhase::Ready:
            if (!s.enabled() || s.resetting()) {
                fail_port(
                    index,
                    port,
                    reset,
                    s,
                    "USB2 port no longer enabled"
                );
            }

            return nullptr;

        case PortPhase::Failed:
            // Remain failed until a connection
            // change or disconnection occurs.
            return nullptr;

        }

        return "invalid USB2 port state";
    }

}