#pragma once

#include "ports.hpp"

namespace drivers::usb::xhci {

    enum class PortPhase : uint8_t {
        Detached,
        Debouncing,
        Resetting,
        Recovering,
        Ready,
        Failed
    };

    struct PortReset {
		PortPhase phase = PortPhase::Detached;

		uint64_t since = 0;

		bool verified_reset = false;
	};

    // Runtime worker only.
    // Called after acknowledging sampled PORTSC changes.
    // nullptr indicates normal operation.
    const char* service_usb2_port(
        unsigned index,
        const Controller& c,
        unsigned port,
        const SupportedProtocol& protocol,
        const PortStatus& s,
        PortReset& reset
    );

}