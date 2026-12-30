#include "extended.hpp"

#include <kernel/log/log.hpp>
#include <kernel/time/clocksource.hpp>
#include <config.hpp>

namespace drivers::usb::xhci {

    namespace {

        using kernel::KLog;
        using kernel::LogLevel;

        constexpr uint32_t PAGE_BYTES = 4096;

        constexpr uint8_t CAP_LEGACY = 1;
        constexpr uint8_t CAP_PROTOCOL = 2;

        ExtendedCapabilities inventories[MAX_CONTROLLERS] {};

        bool scanned = false;

		void diagnostic_pause() {
			if constexpr (config::XHCI_DIAGNOSTIC_PAUSE_MS == 0) {
				return;
			}

			if (!kernel::time::healthy()) {
				return;
			}

			const uint64_t duration =
				uint64_t(config::XHCI_DIAGNOSTIC_PAUSE_MS)
					* 1'000'000ull;

			const uint64_t start =
				kernel::time::monotonic_ns();

			for (
				uint64_t poll = 0;
				poll < 100'000'000ull;
				++poll
			) {
				if (
					kernel::time::monotonic_ns() - start
						>= duration

					|| !kernel::time::healthy()
				) {
					return;
				}

				asm volatile("pause" ::: "memory");
			}
		}

        bool fits(
            uint32_t offset,
            uint32_t size
        ) {
            return offset >= 0x20
                && (offset & 3u) == 0
                && size <= PAGE_BYTES
                && offset <= PAGE_BYTES - size;
        }

        bool payload_fits(
            uint32_t offset,
            uint32_t size,
            uint32_t next
        ) {
            return fits(offset, size)
                && (
                    next == 0
                    || size <= next - offset
                );
        }

        // Call only after validating the complete
        // register range.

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

        void write32(
            const Controller& c,
            uint32_t offset,
            uint32_t value
        ) {
            *reinterpret_cast<
                volatile uint32_t*
            >(
                c.mmio_virtual + offset
            ) = value;
        }

        const char* read_protocol(
            const Controller& c,
            ExtendedCapabilities& e,
            uint32_t offset,
            uint32_t header,
            uint32_t next
        ) {
            if (!payload_fits(offset, 16, next)) {
                return "truncated Supported Protocol capability";
            }

            if (e.protocol_count == MAX_PROTOCOLS) {
                return "too many Supported Protocol capabilities";
            }

            const uint32_t info =
                read32(c, offset + 8);

            const uint32_t slot =
                read32(c, offset + 12);

            SupportedProtocol p {};

            p.offset = offset;
            p.name = read32(c, offset + 4);

            p.major = uint8_t(header >> 24);
            p.minor = uint8_t(header >> 16);

            p.first_port = uint8_t(info);
            p.port_count = uint8_t(info >> 8);

            p.protocol_defined =
                uint16_t((info >> 16) & 0xfff);

            p.slot_type =
                uint8_t(slot & 0x1f);

            p.speed_id_count =
                uint8_t(info >> 28);

            if (!payload_fits(
                    offset,
                    16u + 4u * p.speed_id_count,
                    next
                )) {
                return "truncated Protocol Speed ID table";
            }

            const unsigned end =
                unsigned(p.first_port) + p.port_count;

            if (
                p.first_port == 0
                || p.port_count == 0
                || end > unsigned(c.max_ports) + 1
            ) {
                return "invalid compatible port range";
            }

            for (
                unsigned port = p.first_port;
                port < end;
                ++port
            ) {
                if (e.port_protocol[port] != 0) {
                    return "overlapping compatible port ranges";
                }
            }

            for (
                unsigned i = 0;
                i < p.speed_id_count;
                ++i
            ) {
                p.speed_ids[i] =
                    read32(c, offset + 16 + 4 * i);
            }

            char name[5] {};

            for (unsigned i = 0; i < 4; ++i) {
                const unsigned ch =
                    (p.name >> (8 * i)) & 0xff;

                name[i] =
                    ch >= 32 && ch <= 126
                        ? char(ch)
                        : '?';
            }

            KLog(
                LogLevel::Info,
                "    %s %x.%02x: ports %u-%u, slot type=%u, PSI=%u",
                name,
                unsigned(p.major),
                unsigned(p.minor),
                unsigned(p.first_port),
                end - 1,
                unsigned(p.slot_type),
                unsigned(p.speed_id_count)
            );

            for (
                unsigned i = 0;
                i < p.speed_id_count;
                ++i
            ) {
                KLog(
                    LogLevel::Info,
                    "      PSI[%u]=%08x",
                    i,
                    unsigned(p.speed_ids[i])
                );
            }

            e.protocols[e.protocol_count] = p;

            ++e.protocol_count;

            for (
                unsigned port = p.first_port;
                port < end;
                ++port
            ) {
                e.port_protocol[port] =
                    uint8_t(e.protocol_count);
            }

            e.classified_ports += p.port_count;

            return nullptr;
        }

        const char* inspect(
            const Controller& c,
            ExtendedCapabilities& e
        ) {
            uint32_t offset =
                c.extended_capability_offset;

            while (offset != 0) {

                if (!fits(offset, 4)) {
                    return "extended capability outside mapped page";
                }

                const uint32_t header =
                    read32(c, offset);

                const uint8_t id =
                    uint8_t(header);

                if (
                    header == UINT32_MAX
                    || id == 0
                ) {
                    return "invalid extended capability header";
                }

                const uint32_t delta =
                    ((header >> 8) & 0xff) * 4;

                const uint32_t next =
                    delta ? offset + delta : 0;

                if (next && !fits(next, 4)) {
                    return "next capability outside mapped page";
                }

                KLog(
                    LogLevel::Info,
                    "  xECP +%04x: ID=%02x next=%04x",
                    unsigned(offset),
                    unsigned(id),
                    unsigned(next)
                );

                if (id == CAP_LEGACY) {

                    if (!payload_fits(offset, 8, next)) {
                        return "truncated USB Legacy Support capability";
                    }

                    if (e.legacy_offset != 0) {
                        return "duplicate USB Legacy Support capability";
                    }

                    const uint32_t control =
                        read32(c, offset + 4);

                    if (control == UINT32_MAX) {
                        return "invalid USBLEGCTLSTS read";
                    }

                    e.legacy_offset = offset;

                    KLog(
                        LogLevel::Info,
                        "    Legacy: BIOS=%u OS=%u CTLSTS=%08x",
                        unsigned((header >> 16) & 1),
                        unsigned((header >> 24) & 1),
                        unsigned(control)
                    );

                } else if (id == CAP_PROTOCOL) {

                    if (
                        const char* error =
                            read_protocol(
                                c,
                                e,
                                offset,
                                header,
                                next
                            )
                    ) {
                        return error;
                    }
                }

                offset = next;
            }

            e.valid = true;

            return nullptr;
        }

        constexpr uint32_t BIOS_OWNED =
            1u << 16;

        constexpr uint32_t OS_OWNED =
            1u << 24;

        constexpr uint32_t OWNERSHIP_MASK =
            BIOS_OWNED | OS_OWNED;

        constexpr uint32_t SMI_ENABLES =
              (1u << 0)
            | (1u << 4)
            | (7u << 13);

        constexpr uint32_t SMI_PRESERVE =
              (7u << 1)
            | (0xffu << 5)
            | (7u << 17);

        constexpr uint32_t SMI_CHANGE_STATUS =
            7u << 29;

        const char* acquire(
            const Controller& c,
            uint32_t offset
        ) {
            uint32_t support =
                read32(c, offset);

            if (uint8_t(support) != CAP_LEGACY) {
                return "legacy register no longer valid";
            }

            if (
                (support & OWNERSHIP_MASK)
                    != OS_OWNED
            ) {
                if (!kernel::time::healthy()) {
                    return "no healthy handoff clock";
                }

                const uint64_t start =
                    kernel::time::monotonic_ns();

                // Modify only the OS ownership byte.
                // Do not write the BIOS semaphore.

                auto* os_byte =
                    reinterpret_cast<volatile uint8_t*>(
                        c.mmio_virtual + offset + 3
                    );

                *os_byte = uint8_t(*os_byte | 1u);

                bool granted = false;

                for (
                    unsigned poll = 0;
                    poll < 10'000'000u;
                    ++poll
                ) {
                    support = read32(c, offset);

                    if (
                        uint8_t(support) != CAP_LEGACY
                    ) {
                        return "legacy support read failed";
                    }

                    if (
                        (support & OWNERSHIP_MASK)
                            == OS_OWNED
                    ) {
                        granted = true;
                        break;
                    }

                    if (
                        kernel::time::monotonic_ns() - start
                            >= 1'000'000'000ull

                        || !kernel::time::healthy()
                    ) {
                        break;
                    }

                    asm volatile(
                        "pause" ::: "memory"
                    );
                }

                if (!granted) {
                    KLog(
                        LogLevel::Warn,
                        "    USBLEGSUP=%08x",
                        unsigned(support)
                    );

                    return "firmware ownership timeout";
                }
            }

            const uint32_t before =
                read32(c, offset + 4);

            if (before == UINT32_MAX) {
                return "invalid USBLEGCTLSTS read";
            }

            write32(
                c,
                offset + 4,
                (before & SMI_PRESERVE)
                    | SMI_CHANGE_STATUS
            );

            const uint32_t after =
                read32(c, offset + 4);

            KLog(
                LogLevel::Info,
                "    USBLEGCTLSTS: %08x -> %08x",
                unsigned(before),
                unsigned(after)
            );

            support = read32(c, offset);

            if (
                (after & SMI_ENABLES) != 0

                || uint8_t(support) != CAP_LEGACY

                || (support & OWNERSHIP_MASK)
                    != OS_OWNED
            ) {
                return "legacy ownership/SMI verification failed";
            }

            return nullptr;
        }

    }

    void inspect_extended_capabilities() {
        if (scanned) {
            return;
        }

        scanned = true;

        for (
            unsigned i = 0;
            i < count() && i < MAX_CONTROLLERS;
            ++i
        ) {
            const Controller* c =
                controller_at(i);

			if (!c) {
				continue;
			}

			diagnostic_pause();

			auto& e = inventories[i];

            const auto& a =
                c->function.address;

            KLog(
                LogLevel::Info,
                "xHCI %04x:%02x:%02x.%u capabilities",
                unsigned(a.segment),
                unsigned(a.bus),
                unsigned(a.device),
                unsigned(a.function)
            );

            if (
                const char* error =
                    inspect(*c, e)
            ) {
                KLog(
                    LogLevel::Warn,
                    "  xECP inspection stopped: %s",
                    error
                );

                continue;
            }

            KLog(
                LogLevel::Info,
                "  Root port coverage: %u/%u",
                e.classified_ports,
                unsigned(c->max_ports)
            );

            if (!e.legacy_offset) {
                e.ownership =
                    Ownership::NotRequired;

                KLog(
                    LogLevel::Info,
                    "  No legacy ownership capability"
                );

                continue;
            }



            if (
                !c->operational_ready

                || e.classified_ports != c->max_ports

                || !e.protocol_count
            ) {
                KLog(
                    LogLevel::Warn,
                    "  Handoff skipped: incomplete controller discovery"
                );

                continue;
            }

            if (
                const char* error =
                    acquire(*c, e.legacy_offset)
            ) {
                e.ownership =
                    Ownership::Failed;

                KLog(
                    LogLevel::Warn,
                    "  Firmware handoff failed: %s",
                    error
                );

            } else {

                e.ownership =
                    Ownership::Acquired;

                KLog(
                    LogLevel::Ok,
                    "  xHCI ownership acquired; legacy SMIs disabled"
                );
            }
        }
    }

    const ExtendedCapabilities* extended_at(
        unsigned index
    ) {
        return
            scanned
            && index < MAX_CONTROLLERS
            && index < count()

            ? &inventories[index]
            : nullptr;
    }

}