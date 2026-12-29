#include "set2.hpp"

namespace drivers::ps2 {

    static uint8_t usage_for(
        uint8_t b,
        bool extended
    ) {
        if (extended) {
            switch (b) {
                case 0x14: return 0xE4; // Right Ctrl
                case 0x11: return 0xE6; // Right Alt
                case 0x1F: return 0xE3; // Left GUI
                case 0x27: return 0xE7; // Right GUI
                case 0x2F: return 0x65; // Application

                case 0x70: return 0x49; // Insert
                case 0x6C: return 0x4A; // Home
                case 0x7D: return 0x4B; // Page Up
                case 0x71: return 0x4C; // Delete
                case 0x69: return 0x4D; // End
                case 0x7A: return 0x4E; // Page Down

                case 0x74: return 0x4F; // Right
                case 0x6B: return 0x50; // Left
                case 0x72: return 0x51; // Down
                case 0x75: return 0x52; // Up

                case 0x4A: return 0x54; // KP Divide
                case 0x5A: return 0x58; // KP Enter
                case 0x7C: return 0x46; // Print Screen

                default: return 0;
            }
        }

        switch (b) {
            // Letters.
            case 0x1C: return 0x04; // A
            case 0x32: return 0x05; // B
            case 0x21: return 0x06; // C
            case 0x23: return 0x07; // D
            case 0x24: return 0x08; // E
            case 0x2B: return 0x09; // F
            case 0x34: return 0x0A; // G
            case 0x33: return 0x0B; // H
            case 0x43: return 0x0C; // I
            case 0x3B: return 0x0D; // J
            case 0x42: return 0x0E; // K
            case 0x4B: return 0x0F; // L
            case 0x3A: return 0x10; // M
            case 0x31: return 0x11; // N
            case 0x44: return 0x12; // O
            case 0x4D: return 0x13; // P
            case 0x15: return 0x14; // Q
            case 0x2D: return 0x15; // R
            case 0x1B: return 0x16; // S
            case 0x2C: return 0x17; // T
            case 0x3C: return 0x18; // U
            case 0x2A: return 0x19; // V
            case 0x1D: return 0x1A; // W
            case 0x22: return 0x1B; // X
            case 0x35: return 0x1C; // Y
            case 0x1A: return 0x1D; // Z

            // Number row.
            case 0x16: return 0x1E;
            case 0x1E: return 0x1F;
            case 0x26: return 0x20;
            case 0x25: return 0x21;
            case 0x2E: return 0x22;
            case 0x36: return 0x23;
            case 0x3D: return 0x24;
            case 0x3E: return 0x25;
            case 0x46: return 0x26;
            case 0x45: return 0x27;

            // Editing and punctuation.
            case 0x5A: return 0x28; // Enter
            case 0x76: return 0x29; // Escape
            case 0x66: return 0x2A; // Backspace
            case 0x0D: return 0x2B; // Tab
            case 0x29: return 0x2C; // Space

            case 0x4E: return 0x2D;
            case 0x55: return 0x2E;
            case 0x54: return 0x2F;
            case 0x5B: return 0x30;
            case 0x5D: return 0x31;
            case 0x4C: return 0x33;
            case 0x52: return 0x34;
            case 0x0E: return 0x35;
            case 0x41: return 0x36;
            case 0x49: return 0x37;
            case 0x4A: return 0x38;

            case 0x58: return 0x39; // Caps Lock

            // Function keys.
            case 0x05: return 0x3A; // F1
            case 0x06: return 0x3B;
            case 0x04: return 0x3C;
            case 0x0C: return 0x3D;
            case 0x03: return 0x3E;
            case 0x0B: return 0x3F;
            case 0x83: return 0x40;
            case 0x0A: return 0x41;
            case 0x01: return 0x42;
            case 0x09: return 0x43;
            case 0x78: return 0x44;
            case 0x07: return 0x45; // F12

            case 0x7E: return 0x47; // Scroll Lock
            case 0x77: return 0x53; // Num Lock

            // Numeric keypad.
            case 0x7C: return 0x55;
            case 0x7B: return 0x56;
            case 0x79: return 0x57;

            case 0x69: return 0x59;
            case 0x72: return 0x5A;
            case 0x7A: return 0x5B;
            case 0x6B: return 0x5C;
            case 0x73: return 0x5D;
            case 0x74: return 0x5E;
            case 0x6C: return 0x5F;
            case 0x75: return 0x60;
            case 0x7D: return 0x61;
            case 0x70: return 0x62;
            case 0x71: return 0x63;

            // Additional ISO keyboard key.
            case 0x61: return 0x64;

            // Modifiers.
            case 0x14: return 0xE0; // Left Ctrl
            case 0x12: return 0xE1; // Left Shift
            case 0x11: return 0xE2; // Left Alt
            case 0x59: return 0xE5; // Right Shift

            default:
                return 0;
        }
    }

    void Set2Decoder::reset_prefix() {
        extended_ = false;
        release_ = false;
        pause_ = 0;
    }

    bool Set2Decoder::feed(
        uint8_t b,
        Event& event
    ) {
        static constexpr uint8_t pause_tail[] = {
            0x14,
            0x77,
            0xE1,
            0xF0,
            0x14,
            0xF0,
            0x77
        };

        if (pause_) {
            if (b != pause_tail[pause_ - 1]) {
                reset_prefix();
                return false;
            }

            if (++pause_ == sizeof(pause_tail) + 1) {
                reset_prefix();

                event = {
                    0x48,
                    Action::Pulse
                };

                return true;
            }

            return false;
        }

        if (b == 0xE1) {
            reset_prefix();
            pause_ = 1;
            return false;
        }

        if (b == 0xE0) {
            extended_ = true;
            release_ = false;
            return false;
        }

        if (b == 0xF0) {
            release_ = true;
            return false;
        }

        const uint8_t usage =
            usage_for(b, extended_);

        const bool release = release_;

        reset_prefix();

        if (!usage) {
            return false;
        }

        if (release) {
            if (!held_[usage]) {
                return false;
            }

            held_[usage] = false;

            event = {
                usage,
                Action::Release
            };

        } else {
            event = {
                usage,

                held_[usage]
                    ? Action::Repeat
                    : Action::Press
            };

            held_[usage] = true;
        }

        return true;
    }

}