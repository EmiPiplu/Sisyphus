#include <kernel/input/layout.hpp>
#include <kernel/log/log.hpp>
#include <kernel/panic/panic.hpp>

namespace selftest {

    namespace in = kernel::input;
    namespace layout = kernel::input::layout;

    using in::Key;
    using in::KeyAction;

    using in::modifier::LEFT_SHIFT;
    using in::modifier::LEFT_CONTROL;
    using in::modifier::RIGHT_ALT;

    using in::lock_state::CAPS;
    using in::lock_state::NUM;

    static void require(
        bool condition,
        const char* message
    ) {
        if (!condition) {
            kernel::panic(message);
        }
    }

    static layout::Translation translate(
        Key key,
        in::Modifiers mods = 0,
        in::LockState locks = 0,
        KeyAction action = KeyAction::Press
    ) {
        return layout::translate_uk({
            1,
            1,
            key,
            action,
            mods,
            locks
        });
    }

    static void expect_text(
        Key key,
        char32_t expected,
        in::Modifiers mods = 0,
        in::LockState locks = 0,
        KeyAction action = KeyAction::Press
    ) {
        const auto result =
            translate(
                key,
                mods,
                locks,
                action
            );

        require(
            result.kind == layout::Kind::Text &&
            result.codepoint == expected &&
            result.key == key,

            "Keyboard layout text mismatch"
        );
    }

    static void expect_special(
        Key key,
        Key expected,
        in::Modifiers mods = 0,
        in::LockState locks = 0
    ) {
        const auto result =
            translate(
                key,
                mods,
                locks
            );

        require(
            result.kind == layout::Kind::Special &&
            result.key == expected &&
            result.codepoint == 0,

            "Keyboard layout special key mismatch"
        );
    }

    static void check_mapping() {
        // Verify all 26 letters with every
        // combination of Shift and Caps Lock.

        for (uint8_t i = 0; i < 26; ++i) {
            const auto key =
                static_cast<Key>(
                    uint8_t(Key::A) + i
                );

            expect_text(key, U'a' + i);

            expect_text(
                key, U'A' + i,
                LEFT_SHIFT
            );

            expect_text(
                key, U'A' + i,
                0, CAPS
            );

            expect_text(
                key, U'a' + i,
                LEFT_SHIFT, CAPS
            );
        }

        // Number row.

        static constexpr char32_t shifted[] =
            U"!\"\u00A3$%^&*()";

        for (unsigned i = 0; i < 10; ++i) {
            const auto key =
                static_cast<Key>(
                    uint8_t(Key::Digit1) + i
                );

            expect_text(
                key,
                U"1234567890"[i]
            );

            expect_text(
                key,
                shifted[i],
                LEFT_SHIFT
            );

            expect_text(
                key,
                shifted[i],
                LEFT_SHIFT,
                CAPS
            );
        }

        // UK-specific punctuation.

        expect_text(
            Key::Apostrophe,
            U'@',
            LEFT_SHIFT
        );

        expect_text(
            Key::NonUsHash,
            U'#'
        );

        expect_text(
            Key::Backslash,
            U'~',
            LEFT_SHIFT
        );

        expect_text(
            Key::NonUsBackslash,
            U'\\'
        );

        expect_text(
            Key::NonUsBackslash,
            U'|',
            LEFT_SHIFT
        );

        expect_text(
            Key::Grave,
            U'\u00AC',
            LEFT_SHIFT
        );

        expect_text(
            Key::Digit4,
            U'\u20AC',
            RIGHT_ALT
        );

        expect_text(
            Key::Grave,
            U'\u00A6',
            RIGHT_ALT
        );

        // Keypad numeric mode.

        expect_text(
            Key::Keypad1,
            U'1',
            0,
            NUM
        );

        expect_text(
            Key::Keypad0,
            U'0',
            0,
            NUM
        );

        expect_text(
            Key::KeypadPeriod,
            U'.',
            0,
            NUM
        );

        expect_text(
            Key::Keypad2,
            U'2',
            LEFT_SHIFT
        );

        // Keypad navigation mode.

        expect_special(
            Key::Keypad1,
            Key::End
        );

        expect_special(
            Key::Keypad1,
            Key::End,
            LEFT_SHIFT,
            NUM
        );

        expect_special(
            Key::KeypadPeriod,
            Key::Delete
        );

        expect_special(
            Key::KeypadEnter,
            Key::Enter
        );

        // Special keys and shortcuts.

        expect_special(
            Key::Backspace,
            Key::Backspace
        );

        expect_special(
            Key::C,
            Key::C,
            LEFT_CONTROL
        );

        expect_special(
            Key::Left,
            Key::Left
        );

        expect_text(
            Key::A,
            U'a',
            0,
            0,
            KeyAction::Repeat
        );

        // Non-text events.

        require(
            translate(
                Key::A,
                0,
                0,
                KeyAction::Release
            ).kind == layout::Kind::Ignored &&

            translate(Key::LeftShift).kind ==
                layout::Kind::Ignored &&

            translate(Key::CapsLock).kind ==
                layout::Kind::Ignored &&

            translate(Key::Unknown).kind ==
                layout::Kind::Ignored,

            "Keyboard layout ignored event mismatch"
        );
    }

    static void check_snapshots() {
        static in::InputQueue queue {};

        const auto a =
            queue.register_keyboard();

        const auto b =
            queue.register_keyboard();

        require(
            a != 0 &&
            b != 0 &&
            a != b,

            "Layout test device registration failed"
        );

        auto submit = [&](
            in::DeviceId device,
            Key key,
            KeyAction action
        ) {
            require(
                queue.submit_key(
                    device,
                    key,
                    action
                ) == in::SubmitResult::Queued,

                "Layout test submission failed"
            );
        };

        // Keyboard A enables Caps Lock.

        submit(
            a, Key::CapsLock,
            KeyAction::Press
        );

        require(
            queue.submit_key(
                a,
                Key::CapsLock,
                KeyAction::Press
            ) == in::SubmitResult::Ignored,

            "Caps Lock duplicate press accepted"
        );

        submit(
            a, Key::CapsLock,
            KeyAction::Repeat
        );

        submit(
            a, Key::CapsLock,
            KeyAction::Release
        );

        // Keyboard B types an uppercase A.

        submit(
            b, Key::A,
            KeyAction::Press
        );

        submit(
            b, Key::A,
            KeyAction::Release
        );

        // Keyboard B disables Caps Lock.

        submit(
            b, Key::CapsLock,
            KeyAction::Press
        );

        submit(
            b, Key::CapsLock,
            KeyAction::Release
        );

        // Keyboard B types a lowercase a.

        submit(
            b, Key::A,
            KeyAction::Press
        );

        submit(
            b, Key::A,
            KeyAction::Release
        );

        require(
            queue.statistics().locks == 0,

            "Final lock state was not cleared"
        );

        // Translate after Caps Lock has
        // already changed again.

        in::KeyEvent event {};

        unsigned count = 0;
        unsigned characters = 0;

        while (queue.try_pop(event)) {
            ++count;

            require(
                event.locks ==
                    (count <= 5 ? CAPS : 0),

                "Lock state snapshot mismatch"
            );

            const auto translated =
                layout::translate_uk(event);

            if (translated.kind !=
                layout::Kind::Text) {

                continue;
            }

            require(
                characters < 2 &&
                translated.codepoint ==
                    U"Aa"[characters],

                "Delayed layout translation failed"
            );

            ++characters;
        }

        require(
            count == 9 &&
            characters == 2,

            "Layout snapshot event count mismatch"
        );

        // Fill the queue with one press
        // followed by repeated events.

        submit(
            a, Key::B,
            KeyAction::Press
        );

        for (size_t i = 1;
             i < in::QUEUE_CAPACITY;
             ++i) {

            submit(
                a, Key::B,
                KeyAction::Repeat
            );
        }

        require(
            queue.submit_key(
                a,
                Key::CapsLock,
                KeyAction::Press
            ) == in::SubmitResult::Dropped &&

            queue.statistics().locks == CAPS,

            "Overflow corrupted lock state"
        );

        while (queue.try_pop(event)) {
            require(
                event.locks == 0,

                "Earlier event lock snapshot changed"
            );
        }

        submit(
            a, Key::B,
            KeyAction::Release
        );

        submit(
            a, Key::CapsLock,
            KeyAction::Release
        );

        submit(
            a, Key::C,
            KeyAction::Press
        );

        require(
            queue.try_pop(event) &&
            queue.try_pop(event) &&
            queue.try_pop(event) &&

            event.locks == CAPS &&

            layout::translate_uk(
                event
            ).codepoint == U'C',

            "Layout did not recover after dropped lock event"
        );
    }

    void keyboard_layout() {
        check_mapping();
        check_snapshots();

        kernel::KLog(
            kernel::LogLevel::Ok,

            "UK keyboard layout self-test PASSED"
        );
    }

}