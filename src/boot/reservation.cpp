#include "reservations.hpp"
#include "boot_protocol.hpp"
#include "../arch/x86_64/serial.hpp"

namespace boot {

    static const char* reservation_name(uint32_t kind) {
        switch (kind) {
            case 1: return "Kernel image";
            case 2: return "Page tables";
            case 3: return "Bootstrap stack";
            case 4: return "Boot block";
            case 5: return "Module";
            case 6: return "Firmware data";
            case 7: return "Transition";
            case 8: return "Framebuffer";
            case 9: return "Other";
            default: return "Unknown";
        }
    }

    static Reservation decode(const uint8_t* bytes) {
        return {
            read_u64(bytes),
            read_u64(bytes + 8),
            read_u32(bytes + 16),
            read_u32(bytes + 20),
        };
    }

    static bool valid_range(
        const Reservation& r,
        uint64_t limit
    ) {
        return r.length != 0
            && (r.physical_start & 0xFFF) == 0
            && (r.length & 0xFFF) == 0
            && r.physical_start < limit
            && r.length <= limit - r.physical_start;
    }

    bool inspect_reservations(
        const uint8_t* payload,
        size_t length,
        uint8_t physical_bits
    ) {
        if (length < 8 ||
            physical_bits < 32 ||
            physical_bits > 52) {
            return false;
        }

        const uint32_t count = read_u32(payload);
        const uint32_t stride = read_u32(payload + 4);

        if (count == 0 ||
            stride < 32 ||
            (stride & 7)) {
            return false;
        }

        if ((length - 8) % stride != 0 ||
            (length - 8) / stride != count) {
            return false;
        }

        const uint64_t limit = 1ull << physical_bits;
        const uint8_t* entries = payload + 8;

        uint64_t total = 0;

        for (uint32_t i = 0; i < count; ++i) {
            const uint8_t* entry =
                entries + size_t(i) * stride;

            const auto a = decode(entry);

            if (!valid_range(a, limit) ||
                read_u64(entry + 24) != 0) {
                return false;
            }

            const uint64_t a_end =
                a.physical_start + a.length;

            for (uint32_t j = 0; j < i; ++j) {
                const auto b = decode(
                    entries + size_t(j) * stride
                );

                const uint64_t b_end =
                    b.physical_start + b.length;

                if (a.physical_start < b_end &&
                    b.physical_start < a_end) {
                    return false;
                }
            }

            total += a.length;

            serial::write("  Reservation: ");
            serial::write(reservation_name(a.kind));
            serial::write("\n");

            serial::write("    Physical: ");
            serial::hex(a.physical_start);
            serial::write("\n");

            serial::write("    Length:   ");
            serial::hex(a.length);
            serial::write("\n");

            serial::write("    Release:  ");
            serial::hex(a.release_condition);
            serial::write("\n");
        }

        serial::write("  Reserved bytes: ");
        serial::hex(total);
        serial::write("\n");

        serial::write("Reservation check PASSED\n");

        return true;
    }

}