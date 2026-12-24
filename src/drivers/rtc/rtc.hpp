#pragma once

#include <kernel/time/calendar.hpp>

namespace x86_64::rtc {

    struct Reading {
        kernel::time::DateTime date;

        uint64_t sampled_ns;

        uint8_t century_register;

        bool binary_mode;
        bool hour_24;
    };

    // nullptr on success, diagnostic string otherwise.
    const char* read(Reading& out);

    bool self_test();

}