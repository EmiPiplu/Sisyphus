#pragma once

#include "set2.hpp"

namespace drivers::ps2 {

    using Sink = void (*)(const Event&);

    enum class Status : uint8_t {
        Ready,
        NotPresent,
        Unsupported,
        Failed
    };

    struct Result {
        Status status;
        const char* detail;
    };

    Result start(
        Sink sink,
        bool allow_unknown_controller = false
    );

}