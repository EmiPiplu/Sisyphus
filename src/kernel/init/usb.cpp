#include "init.hpp"

#include <drivers/pci/pci.hpp>
#include <drivers/usb/xhci/xhci.hpp>

#include <kernel/log/log.hpp>
#include <config.hpp>
#include <drivers/usb/xhci/extended.hpp>
#include <drivers/usb/xhci/reset.hpp>
#include <drivers/usb/xhci/device_memory.hpp>

namespace kernel::init {

    void usb(
        const boot::BootSnapshot& snapshot
    ) {
        if (!drivers::pci::initialise()) {
            KLog(
                LogLevel::Warn,
                "PCI configuration mechanism 1 unavailable"
            );

            return;
        }

        const auto r =
            drivers::usb::xhci::discover(
                snapshot
            );

		drivers::usb::xhci::inspect_extended_capabilities();

		drivers::usb::xhci::reset_discovered_controllers();
	
		drivers::usb::xhci::prepare_device_memory();





		KLog(
            LogLevel::Info,
            "PCI segment 0: %u functions",
            unsigned(r.pci_functions)
        );

        if (!r.found) {
            KLog(
                LogLevel::Info,
                "No xHCI controllers found on segment 0"
            );

            return;
        }

        KLog(
            r.found == r.inspected
                ? LogLevel::Ok
                : LogLevel::Warn,
            "xHCI discovery: %u/%u controllers inspected",
            unsigned(r.inspected),
            unsigned(r.found)
        );


    }

}