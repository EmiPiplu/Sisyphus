#pragma once

#include "iommu.hpp"

namespace acpi {
    struct Table;
}

namespace drivers::iommu::amd {

    const char* parse_ivrs(
        const acpi::Table& table,
        Inventory& result
    );

    const char* inspect(
        const boot::BootSnapshot& snapshot,
        const acpi::Table* mcfg,
        AmdUnit& unit
    );

}