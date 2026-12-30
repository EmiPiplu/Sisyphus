#pragma once

#include <stdint.h>
#include <kernel/input/keys.hpp>

namespace drivers::usb {

    inline constexpr unsigned BOOT_REPORT_BYTES = 8;

    // One state per boot keyboard, not one global keyboard state.
    struct BootKeyboardReport {
        uint8_t modifiers = 0;
        uint8_t keys[6]{};

        static bool contains(const uint8_t* list, uint8_t key) {
            for (unsigned i = 0; i < 6; ++i) {
                if (list[i] == key) {
                    return true;
                }
            }
            return false;
        }

        // Sink receives a HID usage and its new pressed state.
        template<typename Sink>
        bool update(const uint8_t (&report)[BOOT_REPORT_BYTES],
                    Sink&& sink) {
            using kernel::input::Key;
            using kernel::input::valid_key;

            // ErrorRollOver, POSTFail, ErrorUndefined: this is not
            // a trustworthy key-state snapshot. Keep the last good one.
            for (unsigned i = 2; i < BOOT_REPORT_BYTES; ++i) {
                if (report[i] >= 1 && report[i] <= 3) {
                    return false;
                }
            }

            uint8_t next[6]{};
            unsigned count = 0;

            for (unsigned i = 2; i < BOOT_REPORT_BYTES; ++i) {
                const auto key = static_cast<Key>(report[i]);
                if (valid_key(key)
                    && !kernel::input::is_modifier(key)
                    && !contains(next, report[i])) {
                    next[count++] = report[i];
                }
            }

            // Release ordinary keys, then update modifier state,
            // then send new key presses with the new modifiers.
            for (auto key : keys) {
                if (key && !contains(next, key)) {
                    sink(static_cast<Key>(key), false);
                }
            }

            for (unsigned i = 0; i < 8; ++i) {
                const unsigned bit = 1u << i;
                if ((modifiers & bit) && !(report[0] & bit)) {
                    sink(static_cast<Key>(0xe0u + i), false);
                }
            }

            for (unsigned i = 0; i < 8; ++i) {
                const unsigned bit = 1u << i;
                if (!(modifiers & bit) && (report[0] & bit)) {
                    sink(static_cast<Key>(0xe0u + i), true);
                }
            }

            for (auto key : next) {
                if (key && !contains(keys, key)) {
                    sink(static_cast<Key>(key), true);
                }
            }

            modifiers = report[0];
            for (unsigned i = 0; i < 6; ++i) {
                keys[i] = next[i];
            }
            return true;
        }

        template<typename Sink>
        void release(Sink&& sink) {
            const uint8_t empty[BOOT_REPORT_BYTES]{};
            update(empty, sink);
        }
    };

}
