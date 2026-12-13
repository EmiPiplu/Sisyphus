#pragma once

#include <stdint.h>
#include <stddef.h>

namespace x86_64::gdt {

    struct [[gnu::packed]] DescriptorTablePointer {
        uint16_t limit;
        uint64_t base;
    };

    static_assert(sizeof(DescriptorTablePointer) == 10);
    static_assert(offsetof(DescriptorTablePointer, base) == 2);

    inline constexpr uint16_t KERNEL_CODE = 0x08;
    inline constexpr uint16_t KERNEL_DATA = 0x10;
    inline constexpr uint16_t TSS_SELECTOR = 0x18;

    void init();
    bool verify();

    void install_tss_descriptor(
        uint64_t base,
        uint32_t limit
    );

    uint8_t tss_access_byte();

}