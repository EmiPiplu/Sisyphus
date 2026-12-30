#pragma once

#include "xhci.hpp"

namespace drivers::usb::xhci {

    inline constexpr unsigned MAX_PROTOCOLS = 32;

    struct SupportedProtocol {
        uint32_t offset;
        uint32_t name;

        uint8_t major;
        uint8_t minor;

        uint8_t first_port;
        uint8_t port_count;

        uint16_t protocol_defined;

        uint8_t slot_type;
        uint8_t speed_id_count;

        uint32_t speed_ids[15];
    };

    enum class Ownership : uint8_t {
        NotRequested,
        NotRequired,
        Acquired,
        Failed
    };

    struct ExtendedCapabilities {
        bool valid;

        uint32_t legacy_offset;
        Ownership ownership;

        unsigned protocol_count;
        unsigned classified_ports;

        SupportedProtocol protocols[MAX_PROTOCOLS];

        // 0 = unknown;
        // otherwise protocol array index + 1.
        uint8_t port_protocol[256];
    };

    void inspect_extended_capabilities();

    const ExtendedCapabilities* extended_at(
        unsigned index
    );

}