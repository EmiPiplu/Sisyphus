#include "interrupt_topology.hpp"
#include "boot_protocol.hpp"

namespace boot {

    static bool apic_address_ok(
        uint64_t address,
        uint8_t bits
    ) {
        return bits >= 32 &&
               bits <= 52 &&
               address != 0 &&
               (address & 0xFFF) == 0 &&
               address <= (1ull << bits) - 4096;
    }

    static bool flags_ok(uint16_t flags) {
        return !(flags & ~0xFu) &&
               (flags & 3) != 2 &&
               ((flags >> 2) & 3) != 2;
    }

    static bool duplicate_key(
        unsigned group,
        const uint8_t* a,
        const uint8_t* b
    ) {
        switch (group) {

            case 0:
                return read_u32(a) == read_u32(b) ||
                       read_u32(a + 4) == read_u32(b + 4);

            case 1:
                return read_u64(a) == read_u64(b) ||
                       read_u32(a + 8) == read_u32(b + 8) ||
                       read_u32(a + 12) == read_u32(b + 12);

            case 2:
                return a[6] == b[6] &&
                       a[7] == b[7];

            case 3:
                if (a[11] != b[11]) {
                    return false;
                }

                if (a[11] == 1) {
                    return read_u32(a + 4) ==
                           read_u32(b + 4);
                }

                if (a[11] == 2) {
                    return read_u32(a) == read_u32(b) &&
                           a[10] == b[10];
                }

                return a[10] == b[10];

            default:
                return false;
        }
    }

    bool decode_interrupt_topology(
        const uint8_t* payload,
        size_t length,
        uint8_t physical_bits,
        InterruptTopology& out
    ) {
        if (!payload ||
            length < 32 ||
            read_u32(payload + 28) != 0) {
            return false;
        }

        InterruptTopology t {};

        t.local_apic_address =
            read_u64(payload);

        t.madt_flags =
            read_u32(payload + 8);

        t.processor_count =
            read_u32(payload + 12);

        t.io_apic_count =
            read_u32(payload + 16);

        t.override_count =
            read_u32(payload + 20);

        t.nmi_count =
            read_u32(payload + 24);

        if (!apic_address_ok(
            t.local_apic_address,
            physical_bits
        )) {
            return false;
        }

        const uint32_t counts[] = {
            t.processor_count,
            t.io_apic_count,
            t.override_count,
            t.nmi_count
        };

        constexpr size_t strides[] = {
            16, 16, 8, 16
        };

        uint64_t expected = 32;
        uint64_t entries = 0;

        for (unsigned i = 0; i < 4; ++i) {
            expected +=
                uint64_t(counts[i]) * strides[i];

            entries += counts[i];
        }

        if (expected != length ||
            entries > 1024 ||
            t.processor_count == 0) {
            return false;
        }

        // Locate the four record arrays.
        const uint8_t* cursor = payload + 32;

        t.processors = cursor;
        cursor += size_t(t.processor_count) * 16;

        t.io_apics = cursor;
        cursor += size_t(t.io_apic_count) * 16;

        t.overrides = cursor;
        cursor += size_t(t.override_count) * 8;

        t.nmis = cursor;

        const uint8_t* groups[] = {
            t.processors,
            t.io_apics,
            t.overrides,
            t.nmis
        };

        for (unsigned group = 0; group < 4; ++group) {

            for (uint32_t i = 0; i < counts[group]; ++i) {

                const uint8_t* p =
                    groups[group] +
                    size_t(i) * strides[group];

                switch (group) {

                    // Processor record.
                    case 0:
                        if (read_u32(p + 12) != 0) {
                            return false;
                        }

                        if (read_u32(p + 8) & 1) {
                            ++t.enabled_processor_count;
                        }

                        break;

                    // I/O APIC record.
                    case 1:
                        if (!apic_address_ok(
                                read_u64(p),
                                physical_bits
                            ) ||
                            read_u32(p + 8) > 255) {
                            return false;
                        }

                        break;

                    // Interrupt source override.
                    case 2:
                        if (!flags_ok(read_u16(p + 4)) ||
                            p[6] != 0 ||
                            p[7] >= 16) {
                            return false;
                        }

                        break;

                    // NMI record.
                    case 3: {
                        const uint32_t target =
                            read_u32(p);

                        const uint32_t gsi =
                            read_u32(p + 4);

                        const uint8_t lint = p[10];
                        const uint8_t kind = p[11];

                        if (!flags_ok(read_u16(p + 8)) ||
                            read_u32(p + 12) != 0) {
                            return false;
                        }

                        if (kind == 1) {
                            if (target != 0 || lint != 0) {
                                return false;
                            }
                        } else if (kind == 2) {
                            if (gsi != 0 ||
                                lint > 1 ||
                                target == UINT32_MAX) {
                                return false;
                            }
                        } else if (kind == 3) {
                            if (target != 0 ||
                                gsi != 0 ||
                                lint > 1) {
                                return false;
                            }
                        } else {
                            return false;
                        }

                        break;
                    }
                }

                // Reject duplicate or conflicting records.
                for (uint32_t j = 0; j < i; ++j) {

                    const uint8_t* previous =
                        groups[group] +
                        size_t(j) * strides[group];

                    if (duplicate_key(
                        group,
                        p,
                        previous
                    )) {
                        return false;
                    }
                }
            }
        }

        if (t.enabled_processor_count == 0) {
            return false;
        }

        out = t;

        return true;
    }

}