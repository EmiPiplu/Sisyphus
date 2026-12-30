#include "ports.hpp"
#include "reset.hpp"

#include <kernel/log/log.hpp>

namespace drivers::usb::xhci {

    namespace reg = registers;

    bool read_port_status(
        const Controller& c,
        unsigned port,
        PortStatus& status
    ) {
        status = {};

        if (!port || port > c.max_ports) {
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

        if (!reg::read32(
                c,
                offset,
                value
            )
            || value == UINT32_MAX) {

            return false;
        }

        status.raw = value;

        return true;
    }

	bool acknowledge_port_changes(
		const Controller& c,
		unsigned port,
		const SupportedProtocol& protocol,
		const PortStatus& status
	) {
		if (!port
			|| port > c.max_ports

			|| (protocol.major != 2
				&& protocol.major != 3)

			|| protocol.name != 0x20425355u

			|| port < protocol.first_port

			|| port >= unsigned(protocol.first_port)
				+ protocol.port_count) {

			return false;
		}

		// Ordinary persistent fields that must
		// survive a PORTSC write.

		constexpr uint32_t preserve =
			(0xfu << 5)       // PLS
			| reg::PORT_PP     // Port power
			| (3u << 14)       // Port indicators
			| (7u << 25);      // Wake enables

		// WRC and CEC are not applicable to USB2.

		const uint32_t allowed =
			protocol.major == 2

			? reg::PORT_CHANGE_MASK
				& ~((1u << 19) | reg::PORT_CEC)

			: reg::PORT_CHANGE_MASK;

		const uint32_t changes =
			status.changes();

		if (changes & ~allowed) {
			return false;
		}

		if (!changes) {
			return true;
		}

		const uint32_t value =
			(status.raw & preserve)
			| changes;

		return reg::write32(
			c,
			reg::operational(
				c,
				reg::PORT_BASE
					+ (port - 1)
					* reg::PORT_STRIDE
			),
			value
		);
	}

    const SupportedProtocol* protocol_for_port(
        const ExtendedCapabilities& e,
        unsigned port
    ) {
        if (!e.valid || !port || port > 255) {
            return nullptr;
        }

        const unsigned index =
            e.port_protocol[port];

        if (!index
            || index > e.protocol_count
            || index > MAX_PROTOCOLS) {

            return nullptr;
        }

        const auto& p =
            e.protocols[index - 1];

        if (port < p.first_port

            || port >= unsigned(p.first_port)
                + p.port_count

            || p.name != 0x20425355u

            || (p.major != 2 && p.major != 3)) {

            return nullptr;
        }

        return &p;
    }

    namespace {

        using kernel::KLog;
        using kernel::LogLevel;

        const char* link_name(
            const PortStatus& s
        ) {
            if (!s.powered()) {
                return "n/a";
            }

            switch (s.link_state()) {
                case 0: return "U0";
                case 1: return "U1";
                case 2: return "U2";
                case 3: return "U3";
                case 4: return "Disabled";
                case 5: return "RxDetect";
                case 6: return "Inactive";
                case 7: return "Polling";
                case 8: return "Recovery";
                case 9: return "HotReset";
                case 10: return "Compliance";
                case 11: return "Test";
                case 15: return "Resume";

                default: return "Reserved";
            }
        }

        bool speed_ready(
            const SupportedProtocol* p,
            const PortStatus& s
        ) {
            return p
                && s.powered()
                && s.connected()
                && s.enabled()
                && !s.resetting()
                && s.speed_id() != 0;
        }

        const char* speed_name(
            const SupportedProtocol* p,
            const PortStatus& s
        ) {
            if (!s.powered()
                || !s.connected()) {

                return "n/a";
            }

            if (!p) {
                return "unknown protocol";
            }

            if (!speed_ready(p, s)) {
                return p->major == 2
                    ? "await reset"
                    : "not ready";
            }

            const unsigned id =
                s.speed_id();

            if (p->speed_id_count) {

                for (
                    unsigned i = 0;
                    i < p->speed_id_count;
                    ++i
                ) {

                    if (
                        (p->speed_ids[i] & 0xfu)
                            == id
                    ) {

                        return "explicit PSI";
                    }
                }

                return "unlisted PSI";
            }

            if (p->major == 2
                && p->minor == 0) {

                switch (id) {
                    case 1: return "Full-speed";
                    case 2: return "Low-speed";
                    case 3: return "High-speed";

                    default: break;
                }
            }

            if (p->major == 3) {

                if (
                    (p->minor == 0
                        || p->minor == 0x10
                        || p->minor == 0x20)

                    && id == 4
                ) {

                    return "SuperSpeed";
                }

                if (
                    (p->minor == 0x10
                        || p->minor == 0x20)

                    && id == 5
                ) {

                    return "SuperSpeedPlus";
                }
            }

            return "unknown speed";
        }

        void report_psi(
            const SupportedProtocol* p,
            const PortStatus& s
        ) {
            if (!speed_ready(p, s)) {
                return;
            }

            constexpr const char* units[] = {
                "bit/s",
                "kbit/s",
                "Mbit/s",
                "Gbit/s"
            };

            constexpr const char* types[] = {
                "symmetric",
                "reserved",
                "Rx",
                "Tx"
            };

            for (
                unsigned i = 0;
                i < p->speed_id_count;
                ++i
            ) {
                const uint32_t psi =
                    p->speed_ids[i];

                if (
                    (psi & 0xfu)
                        != s.speed_id()
                ) {
                    continue;
                }

                KLog(
                    LogLevel::Info,
                    "    PSI=%08x: %u %s (%s)",

                    unsigned(psi),
                    unsigned(psi >> 16),

                    units[(psi >> 4) & 3u],
                    types[(psi >> 6) & 3u]
                );
            }
        }

        bool report_controller(
            unsigned index,
            const Controller& c,
            const ExtendedCapabilities& e
        ) {
            uint32_t cmd;
            uint32_t sts;

            if (!reg::read32(
                    c,
                    reg::operational(c, reg::USBCMD),
                    cmd
                )

                || !reg::read32(
                    c,
                    reg::operational(c, reg::USBSTS),
                    sts
                )

                || cmd == UINT32_MAX
                || sts == UINT32_MAX

                || (cmd & (
                    reg::CMD_RUN
                    | reg::CMD_ASYNC
                ))

                || !(sts & reg::STS_HALTED)

                || (sts & (
                    reg::STS_CNR
                    | reg::STS_HSE
                    | reg::STS_HCE
                    | reg::STS_SSS
                    | reg::STS_RSS
                ))) {

                KLog(
                    LogLevel::Warn,
                    "xHCI %u: port inventory skipped; not halted-ready",
                    index
                );

                return false;
            }

            unsigned connected = 0;
            unsigned enabled = 0;
            unsigned empty = 0;
            unsigned off = 0;
            unsigned unreadable = 0;
            unsigned unclassified = 0;
            unsigned cold = 0;

            for (
                unsigned port = 1;
                port <= c.max_ports;
                ++port
            ) {
                PortStatus s;

                if (!read_port_status(
                        c,
                        port,
                        s
                    )) {

                    ++unreadable;

                    continue;
                }

                const auto* p =
                    protocol_for_port(e, port);

                if (!p) {
                    ++unclassified;
                }

                if (!s.powered()) {
                    ++off;

                } else if (s.connected()) {
                    ++connected;

                    if (s.enabled()) {
                        ++enabled;
                    }

                } else {
                    ++empty;
                }

                if (s.cold_attach()) {
                    ++cold;
                }

                const bool unusual =
                    !p

                    || s.overcurrent()
                    || s.cold_attach()
                    || s.resetting()

                    || (s.changes() & (
                        reg::PORT_OCC
                        | reg::PORT_CEC
                    ));

                // Avoid printing every normal,
                // empty port.

                if (!s.connected()
                    && s.powered()
                    && !unusual) {

                    continue;
                }

                KLog(
                    unusual
                        ? LogLevel::Warn
                        : LogLevel::Info,

                    "  P%u %s CCS=%u PED=%u PP=%u PR=%u PLS=%s SID=%u SC=%08x",

                    port,

                    !p ? "?"
                        : p->major == 2
                            ? "USB2"
                            : "USB3",

                    unsigned(s.connected()),
                    unsigned(s.enabled()),
                    unsigned(s.powered()),
                    unsigned(s.resetting()),

                    link_name(s),
                    s.speed_id(),
                    unsigned(s.raw)
                );

                if (s.connected()
                    && s.powered()) {

                    KLog(
                        LogLevel::Info,
                        "    Speed: %s",
                        speed_name(p, s)
                    );

                    report_psi(p, s);
                }

                if (s.cold_attach()
                    || s.overcurrent()) {

                    KLog(
                        LogLevel::Warn,
                        "    CAS=%u OCA=%u",
                        unsigned(s.cold_attach()),
                        unsigned(s.overcurrent())
                    );
                }
            }

            KLog(
                unreadable || unclassified
                    ? LogLevel::Warn
                    : LogLevel::Ok,

                "xHCI %u: ports=%u conn=%u enabled=%u empty=%u off=%u",

                index,
                unsigned(c.max_ports),
                connected,
                enabled,
                empty,
                off
            );

            if (unreadable
                || unclassified
                || cold) {

                KLog(
                    LogLevel::Warn,

                    "  Unreadable=%u unclassified=%u cold attach=%u",

                    unreadable,
                    unclassified,
                    cold
                );
            }

            return !unreadable
                && !unclassified;
        }

    }

    void inspect_root_ports() {
        unsigned inspected = 0;

        const unsigned total = count();

        for (
            unsigned i = 0;
            i < total;
            ++i
        ) {
            const auto* c =
                controller_at(i);

            const auto* e =
                extended_at(i);

            const auto* r =
                reset_at(i);

            if (!c
                || !e
                || !e->valid
                || !r
                || r->state != ResetState::Ready) {

                KLog(
                    LogLevel::Warn,
                    "xHCI %u: port inventory skipped; reset not ready",
                    i
                );

                continue;
            }

            KLog(
                LogLevel::Info,
                "xHCI %u: root ports",
                i
            );

            if (report_controller(
                    i,
                    *c,
                    *e
                )) {

                ++inspected;
            }
        }

        KLog(
            inspected == total
                ? LogLevel::Ok
                : LogLevel::Warn,

            "xHCI root ports: %u/%u controllers inspected (halted)",

            inspected,
            total
        );
    }

}