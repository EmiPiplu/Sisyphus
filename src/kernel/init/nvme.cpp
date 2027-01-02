#include "init.hpp"

#include <config.hpp>
#include <drivers/pci/pci.hpp>
#include <drivers/storage/nvme/controller.hpp>
#include <drivers/storage/nvme/admin.hpp>
#include <drivers/iommu/iommu.hpp>
#include <kernel/log/log.hpp>
#include <drivers/storage/nvme/identify.hpp>
#include <drivers/storage/nvme/namespaces.hpp>
#include <drivers/storage/nvme/queue_negotiation.hpp>
#include <drivers/storage/nvme/io_queue.hpp>
#include <drivers/storage/nvme/block_devices.hpp>

namespace kernel::init {

    void nvme(const boot::BootSnapshot& snapshot) {
        if (!drivers::pci::initialise()) {
            KLog(
                LogLevel::Warn,
                "NVMe: PCI configuration unavailable"
            );

            return;
        }

        namespace nv = drivers::nvme;

        const auto report = nv::discover(snapshot);

        if (!report.found) {
            KLog(
                LogLevel::Info,
                "No NVMe controllers on PCI segment 0"
            );

            return;
        }

        KLog(
            report.inspected == report.found
                ? LogLevel::Ok
                : LogLevel::Warn,
            "NVMe discovery: %u/%u controllers inspected (read-only)",
            unsigned(report.inspected),
            unsigned(report.found)
        );

        for (uint32_t i = 0; i < nv::count(); ++i) {
            const auto* c = nv::controller_at(i);
            const auto& a = c->function.address;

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

        nv::initialise_admin_queues();
 	    nv::identify_controllers(snapshot);
	    nv::discover_namespaces();
		nv::negotiate_io_queues();
		nv::create_io_queues(snapshot);
		nv::initialise_io_reads();
		nv::register_block_devices();


    }

}