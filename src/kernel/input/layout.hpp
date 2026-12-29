#pragma once

#include "input.hpp"

namespace kernel::input::layout {

    enum class Kind : uint8_t {
        Ignored,
        Text,
        Special
    };

    struct Translation {
        Kind kind = Kind::Ignored;

        char32_t codepoint = 0;

        Key key = Key::Unknown;
    };

    // Pure translation of a single event snapshot.
    Translation translate_uk(
        const KeyEvent& event
    );

}