#pragma once

#include "controller.hpp"

namespace drivers::nvme::registers {

    inline constexpr uint32_t MAPPED_BYTES = 4096;

    inline constexpr uint32_t CAP = 0x00;
    inline constexpr uint32_t VS = 0x08;
    inline constexpr uint32_t CC = 0x14;
    inline constexpr uint32_t CSTS = 0x1C;
    inline constexpr uint32_t AQA = 0x24;
    inline constexpr uint32_t ASQ = 0x28;
    inline constexpr uint32_t ACQ = 0x30;
    inline constexpr uint32_t DOORBELL_BASE = 0x1000;

    inline constexpr uint32_t CC_EN = 1u << 0;
    inline constexpr uint32_t CC_SHN_MASK = 3u << 14;

    inline constexpr uint32_t CSTS_RDY = 1u << 0;
    inline constexpr uint32_t CSTS_CFS = 1u << 1;
    inline constexpr uint32_t CSTS_SHST_MASK = 3u << 2;

    inline bool read32(
        const Controller& c,
        uint32_t offset,
        uint32_t& out
    ) {
        if (!c.mmio_virtual ||
            (c.mmio_virtual & 0xFFF) ||
            (offset & 3u) ||
            offset > MAPPED_BYTES - 4) {

            return false;
        }

        out = *reinterpret_cast<volatile const uint32_t*>(
            c.mmio_virtual + offset
        );

        return true;
    }

    inline bool read64(
        const Controller& c,
        uint32_t offset,
        uint64_t& out
    ) {
        if (!c.mmio_virtual ||
            (c.mmio_virtual & 0xFFF) ||
            (offset & 7u) ||
            offset > MAPPED_BYTES - 8) {

            return false;
        }

        out = *reinterpret_cast<volatile const uint64_t*>(
            c.mmio_virtual + offset
        );

        return true;
    }

    inline bool write32(
        const Controller& c,
        uint32_t offset,
        uint32_t value
    ) {
        if (!c.mmio_virtual ||
            (c.mmio_virtual & 0xFFF) ||
            (offset != CC && offset != AQA)) {

            return false;
        }

        *reinterpret_cast<volatile uint32_t*>(
            c.mmio_virtual + offset
        ) = value;

        return true;
    }

    inline bool write64(
        const Controller& c,
        uint32_t offset,
        uint64_t value
    ) {
        if (!c.mmio_virtual ||
            (c.mmio_virtual & 0xFFF) ||
            (offset != ASQ && offset != ACQ)) {

            return false;
        }

        *reinterpret_cast<volatile uint64_t*>(
            c.mmio_virtual + offset
        ) = value;

        return true;
    }

}