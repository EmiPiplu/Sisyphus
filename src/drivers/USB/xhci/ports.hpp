#pragma once

#include "extended.hpp"
#include "registers.hpp"

namespace drivers::usb::xhci {

    struct PortStatus {
        uint32_t raw = 0;

        bool connected() const {
            return raw & registers::PORT_CCS;
        }

        bool enabled() const {
            return raw & registers::PORT_PED;
        }

        bool powered() const {
            return raw & registers::PORT_PP;
        }

        bool resetting() const {
            return raw & registers::PORT_RESET;
        }

        bool overcurrent() const {
            return raw & registers::PORT_OCA;
        }

        bool cold_attach() const {
            return raw & registers::PORT_CAS;
        }

        unsigned link_state() const {
            return (raw >> 5) & 0xfu;
        }

        unsigned speed_id() const {
            return (raw >> 10) & 0xfu;
        }

        uint32_t changes() const {
            return raw
                & registers::PORT_CHANGE_MASK;
        }
    };

    // xHCI port IDs are one-based.

    bool read_port_status(
        const Controller& c,
        unsigned port,
        PortStatus& status
    );

    const SupportedProtocol* protocol_for_port(
        const ExtendedCapabilities& e,
        unsigned port
    );

    // Read-only snapshot of reset-ready controllers.

    void inspect_root_ports();

	bool acknowledge_port_changes(
		const Controller& c,
		unsigned port,
		const SupportedProtocol& protocol,
		const PortStatus& status
	);

}