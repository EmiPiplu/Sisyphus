#include "namespaces.hpp"
#include "identify.hpp"
#include "transport.hpp"

#include <kernel/log/log.hpp>
#include <lib/memory.hpp>

namespace drivers::nvme {
    namespace {

        using kernel::KLog;
        using kernel::LogLevel;

        constexpr uint32_t IDENTIFY_BYTES = 4096;

        constexpr uint32_t NS_LIST_ENTRIES =
            IDENTIFY_BYTES / 4;

        constinit NamespaceInventory
            inventories[MAX_CONTROLLERS] {};

        uint16_t le16(const uint8_t* p) {
            return uint16_t(p[0]) |
                   (uint16_t(p[1]) << 8);
        }

        uint32_t le32(const uint8_t* p) {
            return uint32_t(p[0]) |
                   (uint32_t(p[1]) << 8) |
                   (uint32_t(p[2]) << 16) |
                   (uint32_t(p[3]) << 24);
        }

        uint64_t le64(const uint8_t* p) {
            return uint64_t(le32(p)) |
                   (uint64_t(le32(p + 4)) << 32);
        }

        const uint8_t* identify_data(
            uint32_t controller,
            uint32_t nsid,
            uint8_t cns
        ) {
            auto* q = admin_at(controller);

            if (!q ||
                q->state != AdminState::Ready ||
                q->in_flight ||
                !q->scratch.allocated() ||
                !q->scratch.data()) {

                return nullptr;
            }

            const uint64_t address =
                q->scratch.device_address();

            if (!address ||
                (address & 0xFFF)) {

                return nullptr;
            }

            memset(
                q->scratch.data(),
                0,
                IDENTIFY_BYTES
            );

            Submission command {};

            command.cdw0 = 0x06;
            command.nsid = nsid;
            command.prp1 = address;
            command.cdw10 = cns;

            Completion result {};

            if (!submit_admin(
                    controller,
                    command,
                    result
                )) {

                return nullptr;
            }

            if (!result.success()) {
                KLog(
                    LogLevel::Warn,
                    "NVMe %u: Identify CNS=%02x NSID=%u SCT=%u SC=%02x",
                    unsigned(controller),
                    unsigned(cns),
                    unsigned(nsid),
                    unsigned(result.status_type()),
                    unsigned(result.status_code())
                );

                return nullptr;
            }

            return static_cast<const uint8_t*>(
                q->scratch.data()
            );
        }

        bool collect_active(
            uint32_t controller,
            const ControllerIdentity& id,
            NamespaceInventory& inventory
        ) {
            const uint8_t* data =
                identify_data(
                    controller,
                    0,
                    0x02
                );

            if (!data) {
                return false;
            }

            uint32_t previous = 0;
            uint32_t observed = 0;

            bool ended = false;

            for (uint32_t i = 0;
                 i < NS_LIST_ENTRIES;
                 ++i) {

                const uint32_t nsid =
                    le32(data + i * 4);

                if (!nsid) {
                    ended = true;
                    continue;
                }

                if (ended ||
                    nsid <= previous ||
                    nsid == UINT32_MAX ||
                    nsid > id.nn) {

                    inventory.count = 0;

                    KLog(
                        LogLevel::Warn,
                        "NVMe %u: malformed active namespace list",
                        unsigned(controller)
                    );

                    return false;
                }

                previous = nsid;
                ++observed;

                if (inventory.count <
                    MAX_NAMESPACES_PER_CONTROLLER) {

                    inventory.entries[
                        inventory.count++
                    ].nsid = nsid;
                }
            }

            inventory.list_complete =
                ended &&
                observed == inventory.count;

            KLog(
                inventory.list_complete
                    ? LogLevel::Ok
                    : LogLevel::Warn,
                "NVMe %u: active list entries=%u; retained=%u",
                unsigned(controller),
                unsigned(observed),
                unsigned(inventory.count)
            );

            if (!inventory.list_complete) {
                KLog(
                    LogLevel::Warn,
                    "NVMe %u: namespace inventory truncated",
                    unsigned(controller)
                );
            }

            return true;
        }

        bool decode_namespace(
            const Controller& c,
            const uint8_t* data,
            NamespaceInfo& ns
        ) {
            ns.block_count = le64(data);
            ns.capacity_blocks = le64(data + 8);
            ns.used_blocks = le64(data + 16);

            ns.thin_provisioned =
                (data[24] & 1u) != 0;

            ns.protection_type =
                data[29] & 7u;

            if (!ns.block_count ||
                ns.capacity_blocks > ns.block_count ||
                ns.used_blocks > ns.capacity_blocks) {

                ns.detail =
                    "Invalid or inactive namespace geometry";

                return false;
            }

            const uint8_t nlbaf = data[25];
            const uint8_t flbas = data[26];

            const bool nvme2 =
                (c.version >> 16) >= 2;

            if (nlbaf > (nvme2 ? 63u : 15u) ||
                (flbas & 0x80u) ||
                (!nvme2 && (flbas & 0x60u))) {

                ns.detail =
                    "Unsupported LBA format inventory";

                return false;
            }

            ns.format_count = nlbaf + 1;

            ns.format_index = flbas & 0xF;

            if (nvme2 && ns.format_count > 16) {
                ns.format_index |=
                    (flbas & 0x60u) >> 1;
            }

            ns.extended_lba =
                (flbas & 0x10u) != 0;

            if (ns.format_index >= ns.format_count) {
                ns.detail =
                    "Invalid active LBA format index";

                return false;
            }

            const uint8_t* format =
                data + 128 + ns.format_index * 4;

            ns.metadata_bytes = le16(format);
            ns.lba_shift = format[2];

            if (ns.lba_shift < 9 ||
                ns.lba_shift >= 32) {

                ns.detail =
                    "Unsupported logical block size exponent";

                return false;
            }

            ns.block_size =
                uint32_t(1) << ns.lba_shift;

            if (ns.block_count >
                UINT64_MAX / ns.block_size) {

                ns.detail =
                    "Namespace byte size overflows uint64_t";

                return false;
            }

            ns.size_bytes =
                ns.block_count * ns.block_size;

            ns.identified = true;

            if (!ns.capacity_blocks) {
                ns.detail =
                    "Namespace reports no capacity";

            } else if (ns.metadata_bytes ||
                       ns.protection_type) {

                ns.detail =
                    "Metadata or protection information unsupported";

            } else if (ns.block_size > 4096) {
                ns.detail =
                    "Logical block exceeds initial DMA buffer size";

            } else {
                ns.io_compatible = true;
                ns.detail = "Compatible";
            }

            return true;
        }

        void discover_one(
            uint32_t controller,
            NamespaceInventory& inventory
        ) {
            const auto* id = identity_at(controller);
            const auto* c = controller_at(controller);
            const auto* q = admin_at(controller);

            if (!id ||
                !c ||
                !q ||
                q->state != AdminState::Ready) {

                return;
            }

            if (!collect_active(
                    controller,
                    *id,
                    inventory
                )) {

                return;
            }

            for (uint32_t i = 0;
                 i < inventory.count;
                 ++i) {

                if (q->state != AdminState::Ready) {
                    break;
                }

                auto& ns = inventory.entries[i];

                const uint8_t* data =
                    identify_data(
                        controller,
                        ns.nsid,
                        0x00
                    );

                if (!data) {
                    ns.detail =
                        "Identify Namespace failed";

                    KLog(
                        LogLevel::Warn,
                        "NVMe %u NSID=%u: %s",
                        unsigned(controller),
                        unsigned(ns.nsid),
                        ns.detail
                    );

                    continue;
                }

                if (!decode_namespace(
                        *c,
                        data,
                        ns
                    )) {

                    KLog(
                        LogLevel::Warn,
                        "NVMe %u NSID=%u: %s",
                        unsigned(controller),
                        unsigned(ns.nsid),
                        ns.detail
                    );

                    continue;
                }

                ++inventory.identified;

                if (ns.io_compatible) {
                    ++inventory.compatible;
                }

                KLog(
                    LogLevel::Info,
                    "NVMe %u NSID=%u: %llu blocks x %u bytes; %llu MiB",
                    unsigned(controller),
                    unsigned(ns.nsid),
                    (unsigned long long)ns.block_count,
                    unsigned(ns.block_size),
                    (unsigned long long)(
                        ns.size_bytes /
                        (1024ull * 1024)
                    )
                );

                KLog(
                    LogLevel::Info,
                    "  NCAP=%llu NUSE=%llu Thin=%u",
                    (unsigned long long)ns.capacity_blocks,
                    (unsigned long long)ns.used_blocks,
                    unsigned(ns.thin_provisioned)
                );

                KLog(
                    ns.io_compatible
                        ? LogLevel::Ok
                        : LogLevel::Warn,
                    "  LBAF=%u formats=%u metadata=%u PI=%u: %s",
                    unsigned(ns.format_index),
                    unsigned(ns.format_count),
                    unsigned(ns.metadata_bytes),
                    unsigned(ns.protection_type),
                    ns.detail
                );
            }
        }

    }

    const NamespaceInventory* namespace_inventory(
        uint32_t controller
    ) {
        if (controller >= count() ||
            controller >= MAX_CONTROLLERS ||
            !inventories[controller].attempted) {

            return nullptr;
        }

        return &inventories[controller];
    }

    void discover_namespaces() {
        const uint32_t total = count();

        for (uint32_t i = 0;
             i < total && i < MAX_CONTROLLERS;
             ++i) {

            auto& inventory = inventories[i];

            if (!inventory.attempted) {
                inventory.attempted = true;

                discover_one(
                    i,
                    inventory
                );
            }

            KLog(
                inventory.list_complete &&
                inventory.identified == inventory.count
                    ? LogLevel::Ok
                    : LogLevel::Warn,
                "NVMe %u: namespaces %u/%u identified; %u compatible%s",
                unsigned(i),
                unsigned(inventory.identified),
                unsigned(inventory.count),
                unsigned(inventory.compatible),
                inventory.list_complete
                    ? ""
                    : " (incomplete inventory)"
            );
        }
    }

}