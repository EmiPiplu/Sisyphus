#pragma once

#include <stdint.h>

namespace drivers::ps2 {

    enum class Action : uint8_t {
        Press,
        Release,
        Repeat,
        Pulse
    };

    struct Event {
        uint8_t usage;
        Action action;
    };

    class Set2Decoder {
        bool extended_ = false;
        bool release_ = false;

        uint8_t pause_ = 0;

        bool held_[256] {};

    public:
        void reset_prefix();

        bool feed(
            uint8_t byte,
            Event& event
        );
    };

}