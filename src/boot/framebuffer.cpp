#include "framebuffer.hpp"
#include "boot_protocol.hpp"

namespace boot {

    static bool contiguous_mask(uint32_t mask) {
        if (mask == 0) {
            return false;
        }

        mask >>= __builtin_ctz(mask);

        return (mask & (mask + 1u)) == 0;
    }

    bool decode_framebuffer(
        const uint8_t* payload,
        size_t length,
        FramebufferInfo& out
    ) {
        if (!payload || length != 64 ||
            read_u32(payload + 36) != 1 ||
            read_u32(payload + 56) != 4 ||
            read_u32(payload + 60) != 0) {
            return false;
        }

        FramebufferInfo fb {
            read_u64(payload),
            read_u64(payload + 8),
            read_u64(payload + 16),

            read_u32(payload + 24),
            read_u32(payload + 28),
            read_u32(payload + 32),

            read_u32(payload + 40),
            read_u32(payload + 44),
            read_u32(payload + 48),
            read_u32(payload + 52),

            4
        };

        if (!fb.physical_base ||
            !fb.virtual_base ||
            !fb.width ||
            !fb.height ||
            !fb.size ||
            (fb.virtual_base & 3) ||
            (fb.physical_base & 3) ||
            (fb.pitch & 3) ||
            fb.pitch < uint64_t(fb.width) * 4 ||
            uint64_t(fb.pitch) * fb.height > fb.size ||
            fb.size > UINT64_MAX - fb.physical_base ||
            fb.size > UINT64_MAX - fb.virtual_base ||
            ((fb.physical_base ^ fb.virtual_base) & 0xFFF)) {
            return false;
        }

        if (!contiguous_mask(fb.red_mask) ||
            !contiguous_mask(fb.green_mask) ||
            !contiguous_mask(fb.blue_mask)) {
            return false;
        }

        if ((fb.red_mask & fb.green_mask) ||
            (fb.red_mask & fb.blue_mask) ||
            (fb.green_mask & fb.blue_mask) ||
            ((fb.red_mask |
              fb.green_mask |
              fb.blue_mask) & fb.reserved_mask)) {
            return false;
        }

        out = fb;

        return true;
    }

}