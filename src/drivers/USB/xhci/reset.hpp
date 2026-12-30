#pragma once

#include "xhci.hpp"

namespace drivers::usb::xhci {

    enum class ResetState : uint8_t {
        NotAttempted,
        Skipped,
        Failed,
        Ready
    };

    struct ResetResult {
        ResetState state;

        uint32_t usb_command;
        uint32_t usb_status;
        uint32_t page_size_mask;
        uint32_t config;

        const char* detail;
    };

    void reset_discovered_controllers();

    const ResetResult* reset_at(
        unsigned index
    );

}