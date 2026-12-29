#pragma once

#include <stdint.h>

namespace boot {
    struct BootSnapshot;
}

namespace acpi {

    struct Table {
        uint64_t physical;
        const uint8_t* bytes;
        uint32_t length;
    };

    const char* initialise(
        const boot::BootSnapshot& snapshot
    );

    const Table& root();

    uint32_t table_count();

    bool table_at(
        uint32_t index,
        Table& out
    );

    bool find_table(
        const char* signature,
        Table& out
    );

	bool find_dsdt(Table& out);

}