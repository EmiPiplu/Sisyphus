#include "layout.hpp"

namespace kernel::input::layout {

    static Translation text(
        Key key,
        char32_t codepoint
    ) {
        return {
            Kind::Text,
            codepoint,
            key
        };
    }

    static Translation special(Key key) {
        return {
            Kind::Special,
            0,
            key
        };
    }

    Translation translate_uk(
        const KeyEvent& event
    ) {
        Key key = event.key;

        if (!valid_key(key) ||
            (event.action != KeyAction::Press &&
             event.action != KeyAction::Repeat) ||
            is_modifier(key) ||
            lock_bit(key) != 0) {

            return {};
        }

        if (key == Key::KeypadEnter) {
            key = Key::Enter;
        }

        const bool shift =
            (event.modifiers &
             modifier::SHIFT) != 0;

        const bool caps =
            (event.locks &
             lock_state::CAPS) != 0;

        const bool num =
            (event.locks &
             lock_state::NUM) != 0;

        // Preserve control chords as semantic keys.

        constexpr Modifiers shortcut_mask =
            modifier::CONTROL |
            modifier::LEFT_ALT |
            modifier::LEFT_GUI |
            modifier::RIGHT_GUI;

        if (event.modifiers & shortcut_mask) {
            return special(key);
        }

        // Right Alt is AltGr in this layout.

        if (event.modifiers & modifier::RIGHT_ALT) {
            switch (key) {
                case Key::Digit4:
                    return text(
                        key,
                        U'\u20AC'
                    ); // Euro

                case Key::Grave:
                    return text(
                        key,
                        U'\u00A6'
                    ); // Broken bar

                default:
                    return special(key);
            }
        }

        const auto code =
            static_cast<uint8_t>(key);

        // Alphabetic characters.

        if (key >= Key::A &&
            key <= Key::Z) {

            const char32_t base =
                (shift != caps)
                    ? U'A'
                    : U'a';

            return text(
                key,
                base + code - uint8_t(Key::A)
            );
        }

        // Number row.

        if (key >= Key::Digit1 &&
            key <= Key::Digit0) {

            static constexpr char32_t normal[] =
                U"1234567890";

            static constexpr char32_t shifted[] =
                U"!\"\u00A3$%^&*()";

            const auto index =
                code - uint8_t(Key::Digit1);

            return text(
                key,
                shift
                    ? shifted[index]
                    : normal[index]
            );
        }

        // Numeric keypad.

        if (key >= Key::Keypad1 &&
            key <= Key::Keypad0) {

            const auto index =
                code - uint8_t(Key::Keypad1);

            if (num != shift) {
                static constexpr char32_t digits[] =
                    U"1234567890";

                return text(
                    key,
                    digits[index]
                );
            }

            static constexpr Key navigation[] = {
                Key::End,
                Key::Down,
                Key::PageDown,

                Key::Left,
                Key::Keypad5,
                Key::Right,

                Key::Home,
                Key::Up,
                Key::PageUp,

                Key::Insert
            };

            return special(
                navigation[index]
            );
        }

        // Punctuation and other printable keys.

        switch (key) {
            case Key::Space:
                return text(key, U' ');

            case Key::Minus:
                return text(
                    key,
                    shift ? U'_' : U'-'
                );

            case Key::Equals:
                return text(
                    key,
                    shift ? U'+' : U'='
                );

            case Key::LeftBracket:
                return text(
                    key,
                    shift ? U'{' : U'['
                );

            case Key::RightBracket:
                return text(
                    key,
                    shift ? U'}' : U']'
                );

            // Accept both common HID positions
            // for the UK #/~ key.

            case Key::Backslash:
            case Key::NonUsHash:
                return text(
                    key,
                    shift ? U'~' : U'#'
                );

            case Key::NonUsBackslash:
                return text(
                    key,
                    shift ? U'|' : U'\\'
                );

            case Key::Semicolon:
                return text(
                    key,
                    shift ? U':' : U';'
                );

            case Key::Apostrophe:
                return text(
                    key,
                    shift ? U'@' : U'\''
                );

            case Key::Grave:
                return text(
                    key,
                    shift ? U'\u00AC' : U'`'
                );

            case Key::Comma:
                return text(
                    key,
                    shift ? U'<' : U','
                );

            case Key::Period:
                return text(
                    key,
                    shift ? U'>' : U'.'
                );

            case Key::Slash:
                return text(
                    key,
                    shift ? U'?' : U'/'
                );

            case Key::KeypadDivide:
                return text(key, U'/');

            case Key::KeypadMultiply:
                return text(key, U'*');

            case Key::KeypadSubtract:
                return text(key, U'-');

            case Key::KeypadAdd:
                return text(key, U'+');

            case Key::KeypadPeriod:
                if (num != shift) {
                    return text(key, U'.');
                }

                return special(Key::Delete);

            default:
                return special(key);
        }
    }

}