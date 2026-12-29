#pragma once

#include <stdint.h>

namespace kernel::input {

    enum class Key : uint8_t {
        Unknown = 0,

        A = 0x04, B, C, D, E, F, G, H, I, J, K, L, M,
        N, O, P, Q, R, S, T, U, V, W, X, Y, Z,

        Digit1 = 0x1E, Digit2, Digit3, Digit4, Digit5,
        Digit6, Digit7, Digit8, Digit9, Digit0,

        Enter = 0x28, Escape, Backspace, Tab, Space,
        Minus, Equals, LeftBracket, RightBracket,
        Backslash, NonUsHash, Semicolon, Apostrophe,
        Grave, Comma, Period, Slash, CapsLock,

        F1 = 0x3A, F2, F3, F4, F5, F6,
        F7, F8, F9, F10, F11, F12,

        PrintScreen = 0x46, ScrollLock, Pause,
        Insert, Home, PageUp, Delete, End, PageDown,
        Right, Left, Down, Up,

        NumLock = 0x53, KeypadDivide, KeypadMultiply,
        KeypadSubtract, KeypadAdd, KeypadEnter,
        Keypad1, Keypad2, Keypad3, Keypad4,
        Keypad5, Keypad6, Keypad7, Keypad8,
        Keypad9, Keypad0, KeypadPeriod,
        NonUsBackslash, Application,

        LeftControl = 0xE0, LeftShift, LeftAlt, LeftGui,
        RightControl, RightShift, RightAlt, RightGui
    };

    using Modifiers = uint8_t;

    namespace modifier {
        inline constexpr Modifiers LEFT_CONTROL  = 1u << 0;
        inline constexpr Modifiers LEFT_SHIFT    = 1u << 1;
        inline constexpr Modifiers LEFT_ALT      = 1u << 2;
        inline constexpr Modifiers LEFT_GUI      = 1u << 3;
        inline constexpr Modifiers RIGHT_CONTROL = 1u << 4;
        inline constexpr Modifiers RIGHT_SHIFT   = 1u << 5;
        inline constexpr Modifiers RIGHT_ALT     = 1u << 6;
        inline constexpr Modifiers RIGHT_GUI     = 1u << 7;

        inline constexpr Modifiers SHIFT =
            LEFT_SHIFT | RIGHT_SHIFT;

        inline constexpr Modifiers CONTROL =
            LEFT_CONTROL | RIGHT_CONTROL;

        inline constexpr Modifiers ALT =
            LEFT_ALT | RIGHT_ALT;
    }

	using LockState = uint8_t;

	namespace lock_state {

		inline constexpr LockState NUM =
			1u << 0;

		inline constexpr LockState CAPS =
			1u << 1;

		inline constexpr LockState SCROLL =
			1u << 2;

	}

	constexpr LockState lock_bit(Key key) {
		switch (key) {
			case Key::NumLock:
				return lock_state::NUM;

			case Key::CapsLock:
				return lock_state::CAPS;

			case Key::ScrollLock:
				return lock_state::SCROLL;

			default:
				return 0;
		}
	}

    constexpr bool valid_key(Key key) {
        const auto code = static_cast<uint8_t>(key);

        return (code >= 0x04 && code <= 0x65) ||
               (code >= 0xE0 && code <= 0xE7);
    }

    constexpr bool is_modifier(Key key) {
        const auto code = static_cast<uint8_t>(key);

        return code >= 0xE0 && code <= 0xE7;
    }

    static_assert(
        static_cast<uint8_t>(Key::Application) == 0x65
    );

    static_assert(
        static_cast<uint8_t>(Key::RightGui) == 0xE7
    );

}