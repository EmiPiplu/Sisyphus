#pragma once

#include "iommu.hpp"

namespace acpi {
    struct Table;
}

namespace drivers::iommu::amd {

    void parse_topology(
        const acpi::Table& table,
        Inventory& result
    );

    void log_topology(
        const Inventory& result
    );

    void report_requester(
        const Inventory& result,
        uint16_t segment,
        uint16_t requester_id
    );

}