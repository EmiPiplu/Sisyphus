#pragma once

#include <stdint.h>

namespace drivers::pci {

    struct Address {
        uint16_t segment;
        uint8_t bus;
        uint8_t device;
        uint8_t function;
    };

    struct Function {
        Address address;

        uint16_t vendor_id;
        uint16_t device_id;

        uint16_t command;
        uint16_t status;

        uint8_t revision;
        uint8_t programming_interface;
        uint8_t subclass;
        uint8_t class_code;

        uint8_t header_type;
    };

    struct MemoryBar {
        uint64_t address;

        bool is_64_bit;
        bool prefetchable;
    };

    enum class CapabilityResult {
        Found,
        Absent,
        Malformed
    };

    using Visitor =
        void (*)(const Function&, void*);

    // BSP boot-time initialisation.
    bool initialise();

    // Configuration mechanism 1:
    // segment zero, first 256 bytes.
    bool read32(
        Address address,
        uint16_t offset,
        uint32_t& out
    );

    bool read_function(
        Address address,
        Function& out
    );

    uint32_t enumerate(
        Visitor visitor,
        void* context
    );

    // Decode BAR0 without probing its size
    // or changing its contents.
    bool memory_bar0(
        const Function& device,
        MemoryBar& out
    );

    CapabilityResult find_capability(
        const Function& device,
        uint8_t id,
        uint8_t& offset
    );

}