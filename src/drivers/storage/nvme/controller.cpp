#include "controller.hpp"
#include "registers.hpp"

#include <arch/x86_64/paging/paging.hpp>
#include <kernel/log/log.hpp>

namespace drivers::nvme {

    namespace {

        using kernel::KLog;
        using kernel::LogLevel;

        namespace reg = registers;

        constinit Controller controllers[MAX_CONTROLLERS]{};
        constinit DiscoveryReport report{};

        bool discovered = false;

        struct ScanContext {
            const boot::BootSnapshot& snapshot;
        };

        const char* inspect(
            const boot::BootSnapshot& snapshot,
            const pci::Function& function,
            Controller& out
        ) {
            pci::MemoryBar bar{};

            if (!pci::memory_bar0(function, bar) ||
                (bar.address & 0xFFF)) {

                return "BAR0 is not assigned, page-aligned MMIO";
            }

            KLog(
                LogLevel::Info,
                "  BAR0=%016llx (%u-bit) MSE=%u BME=%u",
                static_cast<unsigned long long>(
                    bar.address
                ),
                bar.is_64_bit ? 64u : 32u,
                unsigned((function.command >> 1) & 1),
                unsigned((function.command >> 2) & 1)
            );

            // Do not access disabled MMIO decoding.

            if (!(function.command & (1u << 1))) {
                return "PCI memory-space decoding disabled";
            }

            // Check PCI power management state.

            uint8_t pm = 0;

            const auto pm_result =
                pci::find_capability(
                    function,
                    0x01,
                    pm
                );

            if (pm_result ==
                pci::CapabilityResult::Malformed) {

                return "Malformed PCI capability chain";
            }

            if (pm_result ==
                pci::CapabilityResult::Found) {

                uint32_t pmcsr;

                if (pm > 0xF8 ||
                    !pci::read32(
                        function.address,
                        uint16_t(pm + 4),
                        pmcsr
                    ) ||
                    pmcsr == UINT32_MAX) {

                    return "Unreadable PCI PMCSR";
                }

                if (pmcsr & 3u) {
                    return "Controller is not in PCI D0";
                }
            }

            Controller c{};

            c.function = function;
            c.mmio_physical = bar.address;

            if (!x86_64::paging::map_mmio_page(
                    snapshot,
                    c.mmio_physical,
                    c.mmio_virtual
                )) {

                return "MMIO mapping rejected";
            }

            // Read the four principal controller registers.

            if (!reg::read64(
                    c,
                    reg::CAP,
                    c.capabilities.raw
                ) ||
                !reg::read32(
                    c,
                    reg::VS,
                    c.version
                ) ||
                !reg::read32(
                    c,
                    reg::CC,
                    c.configuration
                ) ||
                !reg::read32(
                    c,
                    reg::CSTS,
                    c.status
                )) {

                return "Controller register access rejected";
            }

            // Sanity-check register contents.

            if (!c.capabilities.raw ||
                c.capabilities.raw == UINT64_MAX ||
                c.version == UINT32_MAX ||
                !(c.version >> 16) ||
                c.configuration == UINT32_MAX ||
                c.status == UINT32_MAX) {

                return "Invalid controller register values";
            }

            if (c.capabilities.min_page_bytes() >
                c.capabilities.max_page_bytes()) {

                return "Invalid controller page-size limits";
            }

            out = c;

            return nullptr;
        }

        void visit(
            const pci::Function& f,
            void* context
        ) {
            // Mass Storage / NVM / NVMe.

            if (f.class_code != 0x01 ||
                f.subclass != 0x08 ||
                f.programming_interface != 0x02) {

                return;
            }

            ++report.found;

            const auto& a = f.address;

            KLog(
                LogLevel::Info,
                "NVMe %04x:%02x:%02x.%u [%04x:%04x]",
                unsigned(a.segment),
                unsigned(a.bus),
                unsigned(a.device),
                unsigned(a.function),
                unsigned(f.vendor_id),
                unsigned(f.device_id)
            );

            if (report.inspected == MAX_CONTROLLERS) {
                KLog(
                    LogLevel::Warn,
                    "  NVMe inventory full"
                );

                return;
            }

            const auto& snapshot =
                static_cast<ScanContext*>(
                    context
                )->snapshot;

            Controller c{};

            if (const char* error =
                    inspect(snapshot, f, c)) {

                KLog(
                    LogLevel::Warn,
                    "  NVMe inspection skipped: %s",
                    error
                );

                return;
            }

            controllers[report.inspected++] = c;

            const auto& cap =
                c.capabilities;

            KLog(
                LogLevel::Info,
                "  NVMe %u.%u.%u CAP=%016llx",
                unsigned(c.version >> 16),
                unsigned((c.version >> 8) & 0xFF),
                unsigned(c.version & 0xFF),
                static_cast<unsigned long long>(
                    cap.raw
                )
            );

            KLog(
                LogLevel::Info,
                "  QueueEntries=%u CQR=%u TO=%u*500ms DSTRIDE=%u bytes",
                unsigned(cap.max_queue_entries()),
                unsigned(cap.contiguous_required()),
                unsigned(cap.timeout_units()),
                unsigned(cap.doorbell_stride())
            );

            KLog(
                LogLevel::Info,
                "  CSS=%02x NVM=%u Page=%u-%u bytes",
                unsigned(cap.command_sets()),
                unsigned(cap.nvm_supported()),
                unsigned(cap.min_page_bytes()),
                unsigned(cap.max_page_bytes())
            );

            KLog(
                LogLevel::Info,
                "  CC=%08x CSTS=%08x EN=%u RDY=%u CFS=%u SHST=%u",
                unsigned(c.configuration),
                unsigned(c.status),
                unsigned(
                    bool(c.configuration & reg::CC_EN)
                ),
                unsigned(
                    bool(c.status & reg::CSTS_RDY)
                ),
                unsigned(
                    bool(c.status & reg::CSTS_CFS)
                ),
                unsigned((c.status >> 2) & 3)
            );
        }

    }

    DiscoveryReport discover(
        const boot::BootSnapshot& snapshot
    ) {
        if (!discovered) {
            ScanContext context{snapshot};

            pci::enumerate(
                visit,
                &context
            );

            discovered = true;
        }

        return report;
    }

    uint32_t count() {
        return report.inspected;
    }

    const Controller* controller_at(
        uint32_t index
    ) {
        return index < count()
            ? &controllers[index]
            : nullptr;
    }

}