#pragma once

#include <stdint.h>
#include "tables.hpp"

namespace acpi {

    struct SleepTypes {
        uint8_t a;
        uint8_t b;
    };

    struct SleepScanReport {
        uint32_t term_offset = UINT32_MAX;
        uint32_t operand_offset = UINT32_MAX;
        const char* reason = nullptr;
    };

    // Supports static root-level S5 packages.
    const char* read_s5(
        const Table& dsdt,
        SleepTypes& out,
        SleepScanReport* report = nullptr
    );

}