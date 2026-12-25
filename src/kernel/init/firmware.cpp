#include "init.hpp"
#include <arch/x86_64/interrupts/vectors.hpp>
#include <boot/sentinel/boot_snapshot.hpp>
#include <kernel/panic/panic.hpp>
#include <kernel/log/log.hpp>
#include <drivers/firmware/acpi/tables.hpp>

namespace kernel::init {

void acpi_tables(const boot::BootSnapshot& snapshot) {
    const char* error =
        ::acpi::initialise(snapshot);

    if (error) {
        KLog(LogLevel::Warn, "ACPI: %s", error);

        return;
    }

    const auto& root = ::acpi::root();

    char root_signature[5] {};

    for (unsigned i = 0; i < 4; ++i) {
        root_signature[i] = root.bytes[i];
    }

    KLog(
        LogLevel::Ok,
        "ACPI %s accepted at %016llx",
        root_signature,
        static_cast<unsigned long long>(root.physical)
    );

    uint32_t valid = 0;

    for (uint32_t i = 0;
         i < ::acpi::table_count();
         ++i) {

        ::acpi::Table table {};

        if (!::acpi::table_at(i, table)) {
            KLog(
                LogLevel::Warn,
                "ACPI table entry %u rejected",
                i
            );

            continue;
        }

        char signature[5] {};

        for (unsigned j = 0; j < 4; ++j) {
            const uint8_t c = table.bytes[j];

            signature[j] =
                c >= 32 && c <= 126 ? char(c) : '?';
        }

        KLog(
            LogLevel::Info,
            "ACPI %s: %016llx, %u bytes, rev %u",
            signature,
            static_cast<unsigned long long>(
                table.physical
            ),
            table.length,
            static_cast<unsigned>(table.bytes[8])
        );

        ++valid;
    }

    KLog(
        valid == ::acpi::table_count()
            ? LogLevel::Ok
            : LogLevel::Warn,
        "ACPI tables: %u/%u validated",
        valid,
        ::acpi::table_count()
    );
}

}
