#pragma once

#include <stddef.h>
#include <stdint.h>

#include <kernel/sync/spinlock.hpp>
#include "keys.hpp"

namespace kernel::input {

    using DeviceId = uint32_t;

    inline constexpr DeviceId INVALID_DEVICE = 0;

    inline constexpr size_t MAX_KEYBOARDS = 32;
    inline constexpr size_t QUEUE_CAPACITY = 256;

    enum class KeyAction : uint8_t {
        Press,
        Release,
        Repeat
    };

    enum class SubmitResult : uint8_t {
        Queued,
        Dropped,
        Ignored,
        Invalid
    };

	struct KeyEvent {
		uint64_t sequence;
		DeviceId device;

		Key key;
		KeyAction action;

		Modifiers modifiers;
		LockState locks;
	};

	struct Statistics {
		uint64_t generated;
		uint64_t dropped;

		size_t pending;
		size_t keyboards;

		Modifiers modifiers;
		LockState locks;
	};

    class InputQueue {
        struct Keyboard {
            uint8_t held[32] {};
        };

        sync::SpinLock lock_ {};

        Keyboard keyboards_[MAX_KEYBOARDS] {};
        KeyEvent events_[QUEUE_CAPACITY] {};

        size_t keyboard_count_ = 0;

        size_t head_ = 0;
        size_t tail_ = 0;
        size_t pending_ = 0;

        uint64_t generated_ = 0;
        uint64_t dropped_ = 0;

        Modifiers modifiers_ = 0;
		LockState locks_ = 0;

        bool valid_device_locked(DeviceId device) const;

        void update_modifiers_locked();

    public:
        // IDs are stable for this boot.
        // Device removal is not implemented yet.
        DeviceId register_keyboard();

        // Callable from ordinary IRQ or thread context.
        SubmitResult submit_key(
            DeviceId device,
            Key key,
            KeyAction action
        );

        // One logical consumer.
        // Never blocks waiting for an event.
        bool try_pop(KeyEvent& event);

        bool key_down(
            DeviceId device,
            Key key
        );

        Statistics statistics();
    };

    // The production system-wide input queue.
    InputQueue& queue();

}