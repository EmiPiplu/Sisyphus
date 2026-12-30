#pragma once

#include "ports.hpp"
#include "device_memory.hpp"

namespace drivers::usb::xhci {

    // Boot-time only, before AP bringup.
    void prepare_slot_service(
        const boot::BootSnapshot& snapshot
    );

    // Runtime worker only.
    void observe_slot_port(
        unsigned index,
        unsigned port,
        const SupportedProtocol& protocol,
        const PortStatus& status,
        bool usb2_ready
    );

    const char* service_slot_commands(
        unsigned index,
        const Controller& c,
        DeviceMemory& m
    );

    const char* complete_slot_command(
        unsigned index,
        const Controller& c,
        DeviceMemory& m,
        const Trb& event
    );

	const char* complete_transfer(
		unsigned index,
		const Controller& c,
		DeviceMemory& m,
		const Trb& event
	);

    void release_controller_keyboards(unsigned index);

}