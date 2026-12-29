#include "tables.hpp"

#include <boot/sentinel/boot_snapshot.hpp>
#include <boot/sentinel/boot_protocol.hpp>
#include <arch/x86_64/paging/paging.hpp>

namespace acpi {

    static constexpr uint32_t HEADER_SIZE = 36;

    static constexpr uint32_t MAX_TABLE_SIZE =
        16 * 1024 * 1024;

    static constexpr uint32_t MAX_ROOT_ENTRIES =
        1024;

    static constexpr uint64_t DIRECT_MAP_SIZE =
        1ull << 46;

    static boot::BootSnapshot boot_data {};

    static Table root_table {};

    static uint32_t entry_width = 0;

    static bool matches(
        const uint8_t* bytes,
        const char* signature,
        size_t count
    ) {
        for (size_t i = 0; i < count; ++i) {
            if (bytes[i] !=
                static_cast<uint8_t>(signature[i])) {
                return false;
            }
        }

        return true;
    }

    static bool checksum_valid(
        const uint8_t* bytes,
        size_t length
    ) {
        uint8_t sum = 0;

        for (size_t i = 0; i < length; ++i) {
            sum += bytes[i];
        }

        return sum == 0;
    }
    static const uint8_t* physical_bytes(
        uint64_t physical,
        size_t length
    ) {
        const uint64_t limit =
            1ull << boot_data.paging.payload[28];

        if (!physical
            || !length
            || physical >= limit
            || length > limit - physical
            || physical >= DIRECT_MAP_SIZE
            || length > DIRECT_MAP_SIZE - physical) {
            return nullptr;
        }

        const uint64_t end = physical + length;

        const uint8_t* map =
            boot_data.memory_map.payload;

        const uint32_t stride =
            boot::read_u32(map + 4);

        const uint32_t count =
            boot::read_u32(map + 8);

        uint64_t cursor = physical;

        // Verify the complete range against the memory map.
        while (cursor < end) {
            bool found = false;

            for (uint32_t i = 0; i < count; ++i) {
                const auto* entry =
                    map + 16 + size_t(i) * stride;

                const uint32_t type =
                    boot::read_u32(entry);

                if (type != 9 && type != 10) {
                    continue;
                }

                const uint64_t attributes =
                    boot::read_u64(entry + 32);

                if (!(attributes & 8)
                    || (attributes & (
                        0x2000ull | (1ull << 63)
                    ))) {
                    continue;
                }

                const uint64_t start =
                    boot::read_u64(entry + 8);

                const uint64_t stop =
                    start
                    + boot::read_u64(entry + 24) * 4096;

                if (cursor >= start && cursor < stop) {
                    cursor = stop < end ? stop : end;
                    found = true;

                    break;
                }
            }

            if (!found) {
                return nullptr;
            }
        }

        const uint64_t direct =
            boot::read_u64(
                boot_data.paging.payload + 8
            );

        // Verify that every involved page is actually mapped.
        for (uint64_t page = physical & ~0xFFFull;
             page < end;
             page += 4096) {

            x86_64::paging::Translation mapping {};

            if (!x86_64::paging::translate(
                    direct + page,
                    mapping
                )
                || mapping.physical != page
                || mapping.writable
                || mapping.executable
                || mapping.user_accessible) {
                return nullptr;
            }
        }

        return reinterpret_cast<const uint8_t*>(
            direct + physical
        );
    }
    static bool read_table(
        uint64_t physical,
        Table& out
    ) {
        const auto* header = physical_bytes(
            physical,
            HEADER_SIZE
        );

        if (!header) {
            return false;
        }

        const uint32_t length =
            boot::read_u32(header + 4);

        if (length < HEADER_SIZE
            || length > MAX_TABLE_SIZE) {
            return false;
        }

        const auto* bytes =
            physical_bytes(physical, length);

        if (!bytes
            || !checksum_valid(bytes, length)) {
            return false;
        }

        out = {
            physical,
            bytes,
            length
        };

        return true;
    }
    static bool try_root(
        uint64_t physical,
        const char* signature,
        uint32_t width
    ) {
        Table candidate {};

        if (!read_table(physical, candidate)
            || !matches(candidate.bytes, signature, 4)) {
            return false;
        }

        const uint32_t payload =
            candidate.length - HEADER_SIZE;

        if (payload % width
            || payload / width > MAX_ROOT_ENTRIES) {
            return false;
        }

        root_table = candidate;
        entry_width = width;

        return true;
    }

    const char* initialise(
        const boot::BootSnapshot& snapshot
    ) {
        if (entry_width) {
            return "ACPI already initialised";
        }

        const auto& tag = snapshot.acpi_root;

        if (!tag.payload
            || tag.length < 28
            || tag.length > 4104) {
            return "ACPI root unavailable";
        }

        // Skip the original RSDP physical address.
        const auto* rsdp = tag.payload + 8;

        const size_t length = tag.length - 8;

        if (!matches(rsdp, "RSD PTR ", 8)
            || !checksum_valid(rsdp, 20)) {
            return "Invalid RSDP";
        }

        const uint8_t revision = rsdp[15];

        if (revision >= 2) {
            if (length < 36
                || boot::read_u32(rsdp + 20) != length
                || !checksum_valid(rsdp, length)) {
                return "Invalid extended RSDP";
            }
        } else if (length != 20) {
            return "Invalid legacy RSDP length";
        }

        boot_data = snapshot;

        // Prefer the XSDT on modern hardware.
        if (revision >= 2
            && try_root(
                boot::read_u64(rsdp + 24),
                "XSDT",
                8
            )) {
            return nullptr;
        }

        // Fall back to the legacy RSDT.
        if (try_root(
            boot::read_u32(rsdp + 16),
            "RSDT",
            4
        )) {
            return nullptr;
        }

        return "No readable ACPI root table";
    }
    const Table& root() {
        return root_table;
    }

    uint32_t table_count() {
        if (!entry_width) {
            return 0;
        }

        return (
            root_table.length - HEADER_SIZE
        ) / entry_width;
    }

    bool table_at(
        uint32_t index,
        Table& out
    ) {
        if (index >= table_count()) {
            return false;
        }

        const auto* entry =
            root_table.bytes
            + HEADER_SIZE
            + size_t(index) * entry_width;

        const uint64_t physical =
            entry_width == 8
                ? boot::read_u64(entry)
                : boot::read_u32(entry);

        return read_table(physical, out);
    }

    bool find_table(
        const char* signature,
        Table& out
    ) {
        for (uint32_t i = 0; i < table_count(); ++i) {
            Table candidate {};

            if (table_at(i, candidate)
                && matches(
                    candidate.bytes,
                    signature,
                    4
                )) {
                out = candidate;

                return true;
            }
        }

        return false;
    }

	bool find_dsdt(Table& out) {
		Table fadt {};

		if (!find_table("FACP", fadt) ||
			fadt.length < 44) {

			return false;
		}

		uint64_t address =
			boot::read_u32(fadt.bytes + 40);

		// Prefer the extended 64-bit DSDT address.
		if (fadt.length >= 148) {
			const uint64_t extended =
				boot::read_u64(fadt.bytes + 140);

			if (extended) {
				address = extended;
			}
		}

		Table table {};

		if (!read_table(address, table) ||
			!matches(table.bytes, "DSDT", 4)) {

			return false;
		}

		out = table;

		return true;
	}

}