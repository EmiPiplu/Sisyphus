#pragma once

#include <stdint.h>
#include "tables.hpp"

namespace acpi {

    struct SleepTypes {
        uint8_t a;
        uint8_t b;
    };

    // Supports static root-level S5 packages.
    const char* read_s5(
        const Table& dsdt,
        SleepTypes& out
    );

}