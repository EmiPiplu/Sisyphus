#include "xhci.hpp"

#include <arch/x86_64/paging/paging.hpp>
#include <kernel/log/log.hpp>

namespace drivers::usb::xhci {

    namespace {

        using kernel::KLog;
        using kernel::LogLevel;

        constexpr uint32_t REG_CAPLENGTH =
            0x00;

        constexpr uint32_t REG_HCSPARAMS1 =
            0x04;

        constexpr uint32_t REG_HCSPARAMS2 =
            0x08;

        constexpr uint32_t REG_HCCPARAMS1 =
            0x10;

        constexpr uint32_t REG_DBOFF =
            0x14;

        constexpr uint32_t REG_RTSOFF =
            0x18;

        constexpr uint32_t OP_USBCMD =
            0x00;

        constexpr uint32_t OP_USBSTS =
            0x04;

        constexpr uint32_t OP_PAGESIZE =
            0x08;

        constexpr uint32_t STS_CNR =
            1u << 11;

        Controller controllers[MAX_CONTROLLERS] {};

        DiscoveryReport report {};

        bool discovered = false;

        struct ScanContext {
            const boot::BootSnapshot& snapshot;
        };

        uint32_t read32(
            const Controller& c,
            uint32_t offset
        ) {
            return *reinterpret_cast<
                volatile const uint32_t*
            >(
                c.mmio_virtual + offset
            );
        }

        const char* inspect(
            const boot::BootSnapshot& snapshot,
            const pci::Function& f,
            Controller& out
        ) {
            pci::MemoryBar bar {};

            if (!pci::memory_bar0(f, bar)) {
                return "BAR0 is not an assigned memory BAR";
            }

            KLog(
                LogLevel::Info,
                "  BAR0: %016llx (%u-bit), MSE=%u BME=%u",
                static_cast<unsigned long long>(
                    bar.address
                ),
                bar.is_64_bit ? 64u : 32u,
                unsigned((f.command >> 1) & 1),
                unsigned((f.command >> 2) & 1)
            );

            // Don't access a disabled MMIO decoder.
            if (!(f.command & (1u << 1))) {
                return "PCI memory-space decoding disabled";
            }

            // Inspect PCI Power Management.
            uint8_t pm;

            const auto pm_result =
                pci::find_capability(
                    f,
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
                        f.address,
                        uint16_t(pm + 4),
                        pmcsr
                    ) ||
                    pmcsr == UINT32_MAX) {

                    return "Unreadable PCI PMCSR";
                }

                if ((pmcsr & 3) != 0) {
                    return "PCI controller is not in D0";
                }
            }

            if (bar.address & 0xFFF) {
                return "BAR0 is not 4 KiB aligned";
            }

            Controller c {};

            c.function = f;

            c.mmio_physical = bar.address;

            // Only map the first register page.
            if (!x86_64::paging::map_mmio_page(
                    snapshot,
                    c.mmio_physical,
                    c.mmio_virtual
                )) {

                return "MMIO mapping rejected";
            }

            // CAPLENGTH and HCIVERSION share
            // the first DWORD.
            const uint32_t cap =
                read32(c, REG_CAPLENGTH);

            c.capability_length =
                uint8_t(cap);

            c.version =
                uint16_t(cap >> 16);

            if (c.version == 0 ||
                c.version == 0xFFFF ||
                c.capability_length < 0x20 ||
                (c.capability_length & 3)) {

                return "Invalid xHCI capability header";
            }

            const uint32_t hcs1 =
                read32(c, REG_HCSPARAMS1);

            const uint32_t hcs2 =
                read32(c, REG_HCSPARAMS2);

            const uint32_t hcc1 =
                read32(c, REG_HCCPARAMS1);

            const uint32_t db =
                read32(c, REG_DBOFF);

            const uint32_t rt =
                read32(c, REG_RTSOFF);

            if (hcs1 == UINT32_MAX ||
                hcs2 == UINT32_MAX ||
                hcc1 == UINT32_MAX ||
                db == UINT32_MAX ||
                rt == UINT32_MAX) {

                return "Unreadable xHCI capability registers";
            }

            c.max_slots =
                uint8_t(hcs1);

            c.max_interrupters =
                uint16_t((hcs1 >> 8) & 0x7FF);

            c.max_ports =
                uint8_t(hcs1 >> 24);

            if (!c.max_slots ||
                !c.max_interrupters ||
                !c.max_ports) {

                return "Invalid xHCI structural limits";
            }

            c.scratchpads = uint16_t(
                (((hcs2 >> 21) & 0x1F) << 5) |
                ((hcs2 >> 27) & 0x1F)
            );

            c.dma64 =
                (hcc1 & 1) != 0;

            c.context_bytes =
                (hcc1 & (1u << 2)) ? 64 : 32;

            c.extended_capability_offset =
                (hcc1 >> 16) * 4;

            c.doorbell_offset =
                db & ~3u;

            c.runtime_offset =
                rt & ~31u;

            // CAPLENGTH is the operational
            // register-space offset.
            c.usb_status = read32(
                c,
                c.capability_length + OP_USBSTS
            );

            if (c.usb_status == UINT32_MAX) {
                return "Unreadable xHCI operational status";
            }

            c.operational_ready =
                !(c.usb_status & STS_CNR);

            if (c.operational_ready) {
                c.usb_command = read32(
                    c,
                    c.capability_length + OP_USBCMD
                );

                const uint32_t pages = read32(
                    c,
                    c.capability_length + OP_PAGESIZE
                );

                if (pages == UINT32_MAX ||
                    c.usb_command == UINT32_MAX) {

                    return "Unreadable xHCI operational registers";
                }

                c.page_size_mask =
                    uint16_t(pages);
            }

            out = c;

            return nullptr;
        }

        void visit(
            const pci::Function& f,
            void* context
        ) {
            // USB xHCI class tuple.
            if (f.class_code != 0x0C ||
                f.subclass != 0x03 ||
                f.programming_interface != 0x30) {

                return;
            }

            ++report.found;

            const auto a = f.address;

            KLog(
                LogLevel::Info,
                "xHCI %04x:%02x:%02x.%u [%04x:%04x]",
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
                    "  Controller inventory full"
                );

                return;
            }

            const auto& snapshot =
                static_cast<ScanContext*>(
                    context
                )->snapshot;

            Controller c {};

            if (const char* error =
                    inspect(snapshot, f, c)) {

                KLog(
                    LogLevel::Warn,
                    "  xHCI inspection skipped: %s",
                    error
                );

                return;
            }

            controllers[report.inspected++] = c;

            KLog(
                LogLevel::Info,
                "  HCIVERSION=%04x CAPLENGTH=%02x",
                unsigned(c.version),
                unsigned(c.capability_length)
            );

            KLog(
                LogLevel::Info,
                "  Slots=%u Ports=%u Interrupters=%u",
                unsigned(c.max_slots),
                unsigned(c.max_ports),
                unsigned(c.max_interrupters)
            );

            KLog(
                LogLevel::Info,
                "  DMA64=%u Context=%u bytes Scratchpads=%u",
                unsigned(c.dma64),
                unsigned(c.context_bytes),
                unsigned(c.scratchpads)
            );

            KLog(
                LogLevel::Info,
                "  DBOFF=%08x RTSOFF=%08x xECP=%08x",
                unsigned(c.doorbell_offset),
                unsigned(c.runtime_offset),
                unsigned(c.extended_capability_offset)
            );

            KLog(
                LogLevel::Info,
                "  USBSTS=%08x Halted=%u CNR=%u",
                unsigned(c.usb_status),
                unsigned(c.usb_status & 1),
                unsigned(!c.operational_ready)
            );

            if (c.operational_ready) {
                KLog(
                    LogLevel::Info,
                    "  USBCMD=%08x PAGESIZE=%04x",
                    unsigned(c.usb_command),
                    unsigned(c.page_size_mask)
                );
            }
        }

    }

    DiscoveryReport discover(
        const boot::BootSnapshot& snapshot
    ) {
        if (!discovered) {
            ScanContext context {snapshot};

            report.pci_functions =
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