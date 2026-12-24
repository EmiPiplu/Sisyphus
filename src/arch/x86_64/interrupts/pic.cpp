#include "pic.hpp"
#include <arch/x86_64/io.hpp>

namespace x86_64::pic {

    static constexpr uint16_t MASTER_DATA = 0x21;
    static constexpr uint16_t SLAVE_DATA  = 0xA1;

    bool mask_all(MaskState& out) {
        out = {};

        uint64_t flags;

        asm volatile(
            "pushfq; pop %0"
            : "=r"(flags)
            :
            : "memory"
        );

        if (flags & (1ull << 9)) {
            return false;
        }

        // Capture the inherited configuration.
        out.master_before = in8(MASTER_DATA);
        out.slave_before = in8(SLAVE_DATA);

        // Mask every IRQ on both controllers.
        out8(MASTER_DATA, 0xFF);
        out8(SLAVE_DATA, 0xFF);

        // Verify that both controllers accepted the masks.
        out.master_after = in8(MASTER_DATA);
        out.slave_after = in8(SLAVE_DATA);

        return out.master_after == 0xFF &&
               out.slave_after == 0xFF;
    }

}