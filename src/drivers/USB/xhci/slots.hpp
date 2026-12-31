#pragma once

#include "ports.hpp"
#include "device_memory.hpp"

namespace drivers::usb::xhci {

	struct DeviceInfo {
		bool present = false;

		uint16_t vendor_id = 0;
		uint16_t product_id = 0;
		uint16_t bcd_usb = 0;

		uint8_t slot = 0;
		uint8_t address = 0;
		uint8_t speed_id = 0;

		uint8_t class_code = 0;
		uint8_t subclass = 0;
		uint8_t protocol = 0;

		bool configuration_known = false;
		uint8_t interfaces = 0;

		bool first_interface_known = false;
		uint8_t interface_class = 0;
		uint8_t interface_subclass = 0;
		uint8_t interface_protocol = 0;

		bool keyboard_online = false;
	};

	// Runtime worker only.
	void publish_device_inventory(
		unsigned index,
		const Controller& c
	);

	// Any kernel thread. Copies one record.
	// Does not access hardware.
	bool device_info_at(
		unsigned index,
		unsigned port,
		DeviceInfo& out
	);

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