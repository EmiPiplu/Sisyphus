#pragma once

#include <stdint.h>

namespace drivers::usb {

    inline constexpr unsigned CONFIG_HEADER_BYTES = 9;

    struct ConfigurationInfo {
        unsigned length = 0;
        unsigned interfaces = 0;
        unsigned value = 0;
        unsigned attributes = 0;
        unsigned max_power = 0;

        unsigned settings = 0;
        unsigned endpoints = 0;
        unsigned boot_keyboards = 0;
    };

    inline unsigned descriptor_u16(
        const volatile uint8_t* p
    ) {
        return unsigned(p[0])
            | (unsigned(p[1]) << 8);
    }

    inline bool read_configuration_header(
        const volatile uint8_t* data,
        unsigned length,
        ConfigurationInfo& info
    ) {
        info = {};

        if (!data
            || length < CONFIG_HEADER_BYTES
            || data[0] != CONFIG_HEADER_BYTES
            || data[1] != 2) {
            return false;
        }

        info.length =
            descriptor_u16(data + 2);

        info.interfaces = data[4];
        info.value = data[5];
        info.attributes = data[7];
        info.max_power = data[8];

        return info.length >= CONFIG_HEADER_BYTES
            && info.value != 0;
    }

    inline bool boot_keyboard_interface(
        const volatile uint8_t* d
    ) {
        return d[3] == 0
            && d[5] == 3
            && d[6] == 1
            && d[7] == 1;
    }

    inline const char* validate_configuration(
        const volatile uint8_t* data,
        unsigned length,
        ConfigurationInfo& info
    ) {
        if (!read_configuration_header(
                data, length, info)
            || info.length != length) {
            return "configuration header/length mismatch";
        }

        uint8_t seen[256]{};

        unsigned unique = 0;
        unsigned default_settings = 0;

        bool have_interface = false;

        unsigned interface_class = 0;
        unsigned expected = 0;
        unsigned endpoints = 0;

        uint32_t endpoint_mask = 0;

        unsigned previous_type = 2;

        for (unsigned offset = CONFIG_HEADER_BYTES;
             offset < length;) {

            if (length - offset < 2) {
                return "truncated descriptor header";
            }

            const auto* d = data + offset;

            const unsigned size = d[0];
            const unsigned type = d[1];

            if (size < 2
                || size > length - offset) {
                return "invalid descriptor length";
            }

            switch (type) {

            case 2:
                return "nested configuration descriptor";

            case 4: {
                // Interface descriptor.

                if (size < 9) {
                    return "short interface descriptor";
                }

                if (have_interface
                    && endpoints != expected) {
                    return "interface endpoint count mismatch";
                }

                const unsigned number = d[2];
                const unsigned alternate = d[3];

                // Previous descriptors have already
                // passed their bounds checks.

                for (unsigned prior = CONFIG_HEADER_BYTES;
                     prior < offset;
                     prior += data[prior]) {

                    const auto* old = data + prior;

                    if (old[1] == 4
                        && old[2] == number
                        && old[3] == alternate) {
                        return "duplicate interface alternate setting";
                    }
                }

                if (!seen[number]) {
                    ++unique;
                }

                seen[number] |= 1;

                if (alternate == 0) {
                    seen[number] |= 2;
                    ++default_settings;
                }

                have_interface = true;
                interface_class = d[5];
                expected = d[4];

                endpoints = 0;
                endpoint_mask = 0;

                ++info.settings;

                if (boot_keyboard_interface(d)) {
                    ++info.boot_keyboards;
                }

                break;
            }

            case 5: {
                // Endpoint descriptor.

                if (!have_interface || size < 7) {
                    return "invalid endpoint descriptor";
                }

                const unsigned address = d[2];
                const unsigned number = address & 15u;

                if (!number || (address & 0x70u)) {
                    return "invalid endpoint address";
                }

                const unsigned bit =
                    number
                    + ((address & 0x80u) ? 16u : 0u);

                const uint32_t mask = 1u << bit;

                if (endpoint_mask & mask) {
                    return "duplicate endpoint address";
                }

                endpoint_mask |= mask;

                ++endpoints;
                ++info.endpoints;

                if (endpoints > expected) {
                    return "too many interface endpoints";
                }

                break;
            }

            case 0x0b:
                // Interface Association Descriptor.

                if (size < 8
                    || !d[3]
                    || unsigned(d[2]) + unsigned(d[3])
                        > 256) {
                    return "invalid interface association";
                }

                break;

            case 0x21:
                // HID descriptor, but only within
                // an actual HID interface.

                if (have_interface
                    && interface_class == 3) {

                    if (size < 6
                        || !d[5]
                        || 6u + 3u * unsigned(d[5])
                            > size) {
                        return "invalid HID descriptor";
                    }
                }

                break;

            case 0x30:
                // SuperSpeed endpoint companion.

                if (size < 6 || previous_type != 5) {
                    return "invalid SuperSpeed companion";
                }

                break;

            default:
                // Preserve class-specific and
                // vendor-specific descriptors.
                break;
            }

            previous_type = type;

            offset += size;
        }

        if (have_interface && endpoints != expected) {
            return "final interface endpoint count mismatch";
        }

        if (unique != info.interfaces
            || default_settings != unique) {
            return "configuration interface count mismatch";
        }

        return nullptr;
    }

}