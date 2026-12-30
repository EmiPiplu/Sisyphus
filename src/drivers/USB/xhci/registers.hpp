#pragma once

#include "xhci.hpp"

namespace drivers::usb::xhci::registers {

    inline constexpr uint32_t MAPPED_BYTES = 4096;

    inline bool valid32(
        const Controller& c,
        uint32_t offset
    ) {
        return c.mmio_virtual != 0
            && (c.mmio_virtual & 0xfff) == 0
            && (offset & 3u) == 0
            && offset <= MAPPED_BYTES - 4;
    }

    inline bool read32(
        const Controller& c,
        uint32_t offset,
        uint32_t& value
    ) {
        if (!valid32(c, offset)) {
            return false;
        }

        value = *reinterpret_cast<
            volatile const uint32_t*
        >(
            c.mmio_virtual + offset
        );

        return true;
    }

    inline bool write32(
        const Controller& c,
        uint32_t offset,
        uint32_t value
    ) {
        if (!valid32(c, offset)) {
            return false;
        }

        *reinterpret_cast<
            volatile uint32_t*
        >(
            c.mmio_virtual + offset
        ) = value;

        return true;
    }

    // Operational register offsets.

    inline constexpr uint32_t USBCMD = 0x00;
    inline constexpr uint32_t USBSTS = 0x04;
    inline constexpr uint32_t PAGESIZE = 0x08;
    inline constexpr uint32_t CRCR = 0x18;
    inline constexpr uint32_t DCBAAP = 0x30;
    inline constexpr uint32_t CONFIG = 0x38;

    // Offsets relative to an individual interrupter.

    inline constexpr uint32_t IR0 = 0x20;
    inline constexpr uint32_t IMAN = 0x00;
    inline constexpr uint32_t ERSTSZ = 0x08;
    inline constexpr uint32_t ERSTBA = 0x10;
    inline constexpr uint32_t ERDP = 0x18;
	inline constexpr uint32_t ERDP_EHB = 1u << 3;

    inline constexpr uint32_t CRCR_RCS = 1u << 0;
    inline constexpr uint32_t CRCR_CRR = 1u << 3;
    inline constexpr uint32_t IMAN_IE = 1u << 1;

    inline constexpr uint32_t PORT_BASE = 0x400;
    inline constexpr uint32_t PORT_STRIDE = 0x10;

    inline uint32_t operational(
        const Controller& c,
        uint32_t reg
    ) {
        return uint32_t(c.capability_length) + reg;
    }

    // USB Command Register.

    inline constexpr uint32_t CMD_RUN = 1u << 0;
    inline constexpr uint32_t CMD_RESET = 1u << 1;
    inline constexpr uint32_t CMD_INTE = 1u << 2;
    inline constexpr uint32_t CMD_HSEE = 1u << 3;
    inline constexpr uint32_t CMD_LRESET = 1u << 7;
    inline constexpr uint32_t CMD_CSS = 1u << 8;
    inline constexpr uint32_t CMD_CRS = 1u << 9;
    inline constexpr uint32_t CMD_EWE = 1u << 10;

    inline constexpr uint32_t CMD_ASYNC =
          CMD_RESET
        | CMD_LRESET
        | CMD_CSS
        | CMD_CRS;

    inline constexpr uint32_t CMD_EVENTS =
          CMD_INTE
        | CMD_HSEE
        | CMD_EWE;

    // USB Status Register.

    inline constexpr uint32_t STS_HALTED = 1u << 0;
    inline constexpr uint32_t STS_HSE = 1u << 2;
    inline constexpr uint32_t STS_SSS = 1u << 8;
    inline constexpr uint32_t STS_RSS = 1u << 9;
    inline constexpr uint32_t STS_CNR = 1u << 11;
    inline constexpr uint32_t STS_HCE = 1u << 12;

	// Port Status and Control Register.

	inline constexpr uint32_t PORT_CCS = 1u << 0;
	inline constexpr uint32_t PORT_PED = 1u << 1;
	inline constexpr uint32_t PORT_OCA = 1u << 3;
	inline constexpr uint32_t PORT_RESET = 1u << 4;
	inline constexpr uint32_t PORT_PP = 1u << 9;

	inline constexpr uint32_t PORT_OCC = 1u << 20;
	inline constexpr uint32_t PORT_CEC = 1u << 23;
	inline constexpr uint32_t PORT_CAS = 1u << 24;

	inline constexpr uint32_t PORT_CHANGE_MASK =
		0x00fe0000u;

}