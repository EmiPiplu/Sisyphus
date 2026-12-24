#include "modules.hpp"
#include "boot_snapshot.hpp"
#include "boot_protocol.hpp"

namespace boot {

    static Module decode(const uint8_t* entry) {
        return {
            read_u64(entry),
            read_u64(entry + 8),
            read_u64(entry + 16),
            read_u32(entry + 24),
            read_u32(entry + 28),
        };
    }

    static bool module_backed(
        const BootSnapshot& snapshot,
        const Module& module
    ) {
        const auto* mappings = snapshot.mappings.payload;

        const uint32_t count = read_u32(mappings);
        const uint32_t stride = read_u32(mappings + 4);

        uint64_t covered = 0;

        while (covered < module.size) {
            const uint64_t physical =
                module.physical_start + covered;

            const uint64_t virt =
                module.virtual_start + covered;

            uint64_t advance = 0;

            for (uint32_t i = 0; i < count; ++i) {
                const auto* entry =
                    mappings + 8 + size_t(i) * stride;

                // Module mapping, read-only and NX.
                if (read_u32(entry + 32) != 5 ||
                    read_u32(entry + 24) != 1) {
                    continue;
                }

                const uint64_t start = read_u64(entry);
                const uint64_t length = read_u64(entry + 16);

                if (physical < start ||
                    physical - start >= length) {
                    continue;
                }

                const uint64_t offset = physical - start;

                if (read_u64(entry + 8) + offset != virt) {
                    continue;
                }

                advance = length - offset;
                break;
            }

            if (!advance) {
                return false;
            }

            const uint64_t remaining =
                module.size - covered;

            covered += advance < remaining
                ? advance : remaining;
        }

        return true;
    }

    static bool module_reserved(
        const BootSnapshot& snapshot,
        const Module& module
    ) {
        const auto* reservations =
            snapshot.reservations.payload;

        const uint32_t count = read_u32(reservations);
        const uint32_t stride = read_u32(reservations + 4);

        for (uint32_t i = 0; i < count; ++i) {
            const auto* entry =
                reservations + 8 + size_t(i) * stride;

            if (read_u32(entry + 16) != 5) {
                continue;
            }

            const uint64_t start = read_u64(entry);
            const uint64_t length = read_u64(entry + 8);

            if (module.physical_start < start) {
                continue;
            }

            const uint64_t offset =
                module.physical_start - start;

            if (offset <= length &&
                module.size <= length - offset) {
                return true;
            }
        }

        return false;
    }

    bool inspect_modules(
        const BootSnapshot& snapshot
    ) {
        const auto* payload = snapshot.modules.payload;
        const size_t length = snapshot.modules.length;

        if (!payload) {
            return true;
        }

        if (length < 8) {
            return false;
        }

        const uint32_t count = read_u32(payload);
        const uint32_t stride = read_u32(payload + 4);

        if (stride < 40 ||
            (stride & 7) ||
            count > (length - 8) / stride) {
            return false;
        }

        const size_t names_start =
            8 + size_t(count) * stride;

        for (uint32_t i = 0; i < count; ++i) {
            const auto* entry =
                payload + 8 + size_t(i) * stride;

            const Module module = decode(entry);

            const uint32_t name_offset =
                read_u32(entry + 32);

            const uint32_t name_length =
                read_u32(entry + 36);

            if (name_length == 0) {
                if (name_offset != 0) {
                    return false;
                }
            } else if (
                name_offset < names_start ||
                name_offset > length ||
                name_length > length - name_offset
            ) {
                return false;
            }

            if (!module.size ||
                module.size > UINT64_MAX
                    - module.physical_start ||
                module.size > UINT64_MAX
                    - module.virtual_start) {
                return false;
            }

            if (!module_backed(snapshot, module) ||
                !module_reserved(snapshot, module)) {
                return false;
            }
        }

        return true;
    }

    bool find_module(
        const BootSnapshot& snapshot,
        uint32_t kind,
        Module& out
    ) {
        // Requires a previously validated snapshot.
        const auto* payload = snapshot.modules.payload;

        if (!payload) {
            return false;
        }

        const uint32_t count = read_u32(payload);
        const uint32_t stride = read_u32(payload + 4);

        for (uint32_t i = 0; i < count; ++i) {
            const Module module = decode(
                payload + 8 + size_t(i) * stride
            );

            if (module.kind == kind) {
                out = module;
                return true;
            }
        }

        return false;
    }

}