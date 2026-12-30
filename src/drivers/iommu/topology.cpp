#include "topology.hpp"

#include <drivers/firmware/acpi/tables.hpp>
#include <boot/sentinel/boot_protocol.hpp>
#include <kernel/log/log.hpp>

namespace drivers::iommu::amd {

    using boot::read_u16;
    using boot::read_u32;
    using boot::read_u64;

    using kernel::KLog;
    using kernel::LogLevel;

    static bool is_range_start(uint8_t type) {
        return type == 0x03 ||
               type == 0x43 ||
               type == 0x47;
    }

    static bool is_alias(uint8_t type) {
        return type == 0x42 ||
               type == 0x43;
    }

    static bool is_explicit(uint8_t type) {
        return type == 0x02 ||
               type == 0x03 ||
               type == 0x42 ||
               type == 0x43 ||
               type == 0x46 ||
               type == 0x47;
    }

    static const char* parse_scopes(
        const acpi::Table& table,
        Inventory& result,
        AmdUnit& unit
    ) {
        const uint32_t start = unit.block_offset;

        if (!table.bytes ||
            start > table.length ||
            unit.block_length > table.length - start ||
            unit.header_length > unit.block_length) {

            return "Invalid selected IVHD bounds";
        }

        unit.scope_first = result.scopes_used;
        unit.scope_count = 0;

        uint32_t offset =
            start + unit.header_length;

        const uint32_t end =
            start + unit.block_length;

        while (offset < end) {
            const auto* p =
                table.bytes + offset;

            const uint32_t remaining =
                end - offset;

            const uint8_t type = p[0];

            uint32_t size = 0;

            if (type < 0x40) {
                size = 4;
            } else if (type < 0x80) {
                size = 8;
            } else if (type == 0xf0 &&
                       unit.ivhd_type == 0x40) {

                if (remaining < 22) {
                    return "Truncated ACPI named device";
                }

                size = 22u + p[21];
            } else {
                return "Unsupported variable IVHD entry";
            }

            if (size > remaining) {
                return "Truncated IVHD device entry";
            }

            if (type == 0x00 || type == 0x40) {
                for (uint32_t i = 1; i < size; ++i) {
                    if (p[i]) {
                        return "Nonzero IVHD padding";
                    }
                }

                offset += size;
                continue;
            }

            DeviceScope scope {};

            scope.type = type;
            scope.dte = p[3];
            scope.offset = offset;

            scope.first = read_u16(p + 1);
            scope.last = scope.first;

            if (type == 0x01) {
                scope.first = 0;
                scope.last = 0xffff;

            } else if (is_explicit(type)) {

                if (is_alias(type)) {
                    scope.source =
                        read_u16(p + 5);
                }

                if (type == 0x46 ||
                    type == 0x47) {

                    scope.extended =
                        read_u32(p + 4);
                }

                if (is_range_start(type)) {
                    if (remaining - size < 4 ||
                        p[size] != 0x04) {

                        return "Missing IVHD range terminator";
                    }

                    scope.last =
                        read_u16(p + size + 1);

                    if (scope.last < scope.first) {
                        return "Reversed IVHD range";
                    }

                    size += 4;
                }

            } else if (type == 0x48) {

                scope.handle = p[4];
                scope.source = read_u16(p + 5);
                scope.variety = p[7];

            } else if (type == 0xf0) {

                scope.hid = read_u64(p + 4);
                scope.cid = read_u64(p + 12);

                scope.uid_format = p[20];
                scope.uid_length = p[21];

            } else {
                return "Unsupported fixed IVHD entry";
            }

            if (result.scopes_used == MAX_SCOPES) {
                return "IVHD scope inventory full";
            }

            result.scopes[result.scopes_used++] =
                scope;

            ++unit.scope_count;

            offset += size;
        }

        return unit.scope_count
            ? nullptr
            : "IVHD has no device scopes";
    }

    static bool record_memory(
        const uint8_t* p,
        uint16_t size,
        uint32_t preceding_ivhd_offset,
        Inventory& result
    ) {
        if (size != 32 ||
            result.memory_count == MAX_IVMD) {

            return false;
        }

        MemoryDefinition m {};

        m.type = p[0];
        m.flags = p[1];

        m.preceding_ivhd_offset =
            preceding_ivhd_offset;

        m.first =
            m.type == 0x20
                ? 0
                : read_u16(p + 4);

        m.last =
            m.type == 0x20
                ? 0xffff
                : m.type == 0x22
                    ? read_u16(p + 6)
                    : m.first;

        m.physical = read_u64(p + 16);
        m.length = read_u64(p + 24);

        if (m.last < m.first ||
            !m.length ||
            m.physical > UINT64_MAX - m.length) {

            return false;
        }

        result.memory[result.memory_count++] = m;

        return true;
    }

    void parse_topology(
        const acpi::Table& table,
        Inventory& result
    ) {
        result.scopes_used = 0;
        result.memory_count = 0;

        result.topology_complete =
            result.unknown_count == 0 &&
            result.amd_count != 0;

        result.memory_complete =
            result.unknown_count == 0;

        for (unsigned i = 0;
             i < result.amd_count;
             ++i) {

            auto& u = result.amd_units[i];

            u.scope_error =
                parse_scopes(table, result, u);

            if (u.scope_error) {
                result.topology_complete = false;
            }
        }

        // Rewalk the already structurally validated IVRS.
        uint32_t preceding_ivhd_offset = 0;

        for (uint32_t offset = 48;
             offset < table.length;) {

            if (table.length - offset < 4) {
                result.memory_complete = false;
                break;
            }

            const uint8_t* p =
                table.bytes + offset;

            const uint16_t length =
                read_u16(p + 2);

            if (length < 4 ||
                length > table.length - offset) {

                result.memory_complete = false;
                break;
            }

            if (p[0] == 0x10 ||
                p[0] == 0x11 ||
                p[0] == 0x40) {

                preceding_ivhd_offset = offset;
            }

            if (p[0] >= 0x20 &&
                p[0] <= 0x22 &&
                !record_memory(
                    p,
                    length,
                    preceding_ivhd_offset,
                    result
                )) {

                result.memory_complete = false;
            }

            offset += length;
        }
    }

    void log_topology(
        const Inventory& result
    ) {
        for (unsigned i = 0;
             i < result.amd_count;
             ++i) {

            const auto& u = result.amd_units[i];

            KLog(
                LogLevel::Info,
                "IOMMU %u: %u IVHD scopes",
                i,
                u.scope_count
            );

            for (unsigned j = 0;
                 j < u.scope_count;
                 ++j) {

                const auto& s =
                    result.scopes[u.scope_first + j];

                if (s.type == 0x01) {
                    KLog(
                        LogLevel::Info,
                        "  All (unit default): DTE=%02x",
                        unsigned(s.dte)
                    );

                } else if (is_explicit(s.type)) {

                    KLog(
                        LogLevel::Info,
                        "  %04x-%04x type=%02x DTE=%02x",
                        unsigned(s.first),
                        unsigned(s.last),
                        unsigned(s.type),
                        unsigned(s.dte)
                    );

                    if (is_alias(s.type)) {
                        KLog(
                            LogLevel::Info,
                            "    Alias RID=%04x",
                            unsigned(s.source)
                        );
                    }

                    if (s.type == 0x46 ||
                        s.type == 0x47) {

                        KLog(
                            LogLevel::Info,
                            "    Extended=%08x",
                            s.extended
                        );
                    }

                } else if (s.type == 0x48) {

                    KLog(
                        LogLevel::Info,
                        "  Special: variety=%u handle=%u RID=%04x",
                        unsigned(s.variety),
                        unsigned(s.handle),
                        unsigned(s.source)
                    );

                } else if (s.type == 0xf0) {

                    KLog(
                        LogLevel::Info,
                        "  ACPI named RID=%04x HID=%016llx CID=%016llx",
                        unsigned(s.first),
                        (unsigned long long)s.hid,
                        (unsigned long long)s.cid
                    );

                    KLog(
                        LogLevel::Info,
                        "    UID format=%u length=%u",
                        unsigned(s.uid_format),
                        unsigned(s.uid_length)
                    );
                }
            }

            if (u.scope_error) {
                KLog(
                    LogLevel::Warn,
                    "  Partial scope inventory: %s",
                    u.scope_error
                );
            }
        }

        for (unsigned i = 0;
             i < result.memory_count;
             ++i) {

            const auto& m = result.memory[i];

            KLog(
                LogLevel::Info,
                "IVMD %u: type=%02x RID=%04x-%04x flags=%02x",
                i,
                unsigned(m.type),
                unsigned(m.first),
                unsigned(m.last),
                unsigned(m.flags)
            );

            KLog(
                LogLevel::Info,
                "  SPA=%016llx length=%016llx",
                (unsigned long long)m.physical,
                (unsigned long long)m.length
            );

            KLog(
                LogLevel::Info,
                "  Preceding IVHD offset=%08x",
                m.preceding_ivhd_offset
            );

            if (m.flags & 8u) {
                KLog(
                    LogLevel::Info,
                    "  Exclusion requested by firmware"
                );
            } else {
                KLog(
                    LogLevel::Info,
                    "  Unity=%u read=%u write=%u (firmware request)",
                    unsigned(m.flags & 1),
                    unsigned((m.flags >> 1) & 1),
                    unsigned((m.flags >> 2) & 1)
                );
            }
        }

        KLog(
            result.topology_complete &&
            result.memory_complete
                ? LogLevel::Ok
                : LogLevel::Warn,

            "IVRS inventory: %u scopes (%s), %u/%u memory definitions (%s)",

            result.scopes_used,

            result.topology_complete
                ? "complete"
                : "partial",

            result.memory_count,
            result.ivmd_count,

            result.memory_complete
                ? "complete"
                : "partial"
        );
    }

    static const char* translation_name(
        TranslationState s
    ) {
        switch (s) {
            case TranslationState::Enabled:
                return "enabled";

            case TranslationState::Disabled:
                return "disabled";

            default:
                return "unknown";
        }
    }

    void report_requester(
        const Inventory& result,
        uint16_t segment,
        uint16_t requester_id
    ) {
        unsigned matches = 0;
        bool unknown_live = false;

        for (unsigned i = 0;
             i < result.amd_count;
             ++i) {

            const auto& u = result.amd_units[i];

            if (u.segment != segment) {
                continue;
            }

            bool explicit_match = false;
            bool default_match = false;

            for (unsigned j = 0;
                 j < u.scope_count;
                 ++j) {

                const auto& s =
                    result.scopes[u.scope_first + j];

                if (s.type == 0x01) {
                    default_match = true;

                } else if (is_explicit(s.type) &&
                           requester_id >= s.first &&
                           requester_id <= s.last) {

                    explicit_match = true;

                    if (is_alias(s.type)) {
                        KLog(
                            LogLevel::Info,
                            "  IOMMU %u reports alias RID=%04x",
                            i,
                            unsigned(s.source)
                        );
                    }
                }
            }

            if (!explicit_match &&
                !default_match) {

                continue;
            }

            ++matches;

            unknown_live |=
                u.translation ==
                    TranslationState::Unknown;

            KLog(
                LogLevel::Info,
                "  IOMMU %u: %s; translation=%s",
                i,

                explicit_match
                    ? "explicit scope"
                    : "all-scope candidate",

                translation_name(u.translation)
            );
        }

        unsigned memory_matches = 0;

        for (unsigned i = 0;
             i < result.memory_count;
             ++i) {

            const auto& m = result.memory[i];

            if (m.type == 0x20 ||
                (requester_id >= m.first &&
                 requester_id <= m.last)) {

                ++memory_matches;
            }
        }

        KLog(
            LogLevel::Info,
            "  Firmware scope candidates=%u IVMD numeric RID matches=%u",
            matches,
            memory_matches
        );

        if (unknown_live) {
            KLog(
                LogLevel::Warn,
                "  Live translation state unknown"
            );
        }

        if (result.ivinfo & 2u) {
            KLog(
                LogLevel::Warn,
                "  Firmware advertises pre-boot DMA remapping"
            );
        }

        if (!result.topology_complete ||
            !result.memory_complete ||
            matches != 1 ||
            result.dmar_present) {

            KLog(
                LogLevel::Warn,
                "  DMA topology not conclusive"
            );
        }
    }

}