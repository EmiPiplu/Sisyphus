#include "init.hpp"

#include <drivers/pci/pci.hpp>
#include <drivers/iommu/iommu.hpp>

#include <drivers/usb/xhci/xhci.hpp>
#include <drivers/usb/xhci/extended.hpp>
#include <drivers/usb/xhci/reset.hpp>
#include <drivers/usb/xhci/device_memory.hpp>
#include <drivers/usb/xhci/publish.hpp>
#include <drivers/usb/xhci/ports.hpp>
#include <drivers/usb/xhci/slots.hpp>

#include <kernel/log/log.hpp>

namespace kernel::init {

    void usb(const boot::BootSnapshot& snapshot) {
        if (!drivers::pci::initialise()) {
            KLog(
                LogLevel::Warn,
                "PCI configuration mechanism 1 unavailable"
            );

            return;
        }

        const auto r =
            drivers::usb::xhci::discover(snapshot);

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

        if (!r.inspected) {
            return;
        }

        for (unsigned i = 0;
             i < drivers::usb::xhci::count();
             ++i) {

            const auto* c =
                drivers::usb::xhci::controller_at(i);

            if (!c) {
                continue;
            }

            const auto& a =
                c->function.address;

            const uint16_t rid = uint16_t(
                (uint16_t(a.bus) << 8) |
                (uint16_t(a.device) << 3) |
                uint16_t(a.function)
            );

            drivers::iommu::report_requester(
                a.segment,
                rid
            );
        }

        drivers::usb::xhci::inspect_extended_capabilities();

        drivers::usb::xhci::reset_discovered_controllers();

        drivers::usb::xhci::prepare_device_memory();

		drivers::usb::xhci::publish_device_memory(snapshot);

		drivers::usb::xhci::prepare_slot_service(snapshot);

		drivers::usb::xhci::inspect_root_ports();




    }

}