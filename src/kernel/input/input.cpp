#include "input.hpp"

namespace kernel::input {

    static constinit InputQueue global_queue {};

    InputQueue& queue() {
        return global_queue;
    }

    bool InputQueue::valid_device_locked(
        DeviceId device
    ) const {
        return device != INVALID_DEVICE &&
               device <= keyboard_count_;
    }

    void InputQueue::update_modifiers_locked() {
        modifiers_ = 0;

        for (size_t i = 0;
             i < keyboard_count_;
             ++i) {

            // HID usages E0-E7 occupy exactly
            // one bitmap byte.
            modifiers_ |=
                keyboards_[i].held[0xE0 / 8];
        }
    }

    DeviceId InputQueue::register_keyboard() {
        sync::IrqSpinGuard guard(lock_);

        if (keyboard_count_ == MAX_KEYBOARDS) {
            return INVALID_DEVICE;
        }

        ++keyboard_count_;

        return static_cast<DeviceId>(
            keyboard_count_
        );
    }

    SubmitResult InputQueue::submit_key(
        DeviceId device,
        Key key,
        KeyAction action
    ) {
        if (!valid_key(key)) {
            return SubmitResult::Invalid;
        }

        sync::IrqSpinGuard guard(lock_);

        if (!valid_device_locked(device)) {
            return SubmitResult::Invalid;
        }

        const auto code =
            static_cast<uint8_t>(key);

        const uint8_t mask =
            static_cast<uint8_t>(
                1u << (code % 8)
            );

        auto& byte =
            keyboards_[device - 1].held[code / 8];

        const bool held =
            (byte & mask) != 0;

        switch (action) {
			case KeyAction::Press:
				if (held) {
					return SubmitResult::Ignored;
				}

				byte |= mask;

				// Toggle lock keys only on a new press.
				locks_ ^= lock_bit(key);

				break;

			case KeyAction::Release:
				if (!held) {
					return SubmitResult::Ignored;
				}

				byte &= static_cast<uint8_t>(~mask);
				break;

			case KeyAction::Repeat:
				if (!held) {
					return SubmitResult::Ignored;
				}

				break;

			default:
				return SubmitResult::Invalid;
		}

        if (is_modifier(key)) {
            update_modifiers_locked();
        }

        const KeyEvent event {
			++generated_,
			device,
			key,
			action,
			modifiers_,
			locks_
		};

        // Physical key state remains current
        // even if delivery fails.
        //
        // Never overwrite an event the
        // consumer has yet to read.
        if (pending_ == QUEUE_CAPACITY) {
            ++dropped_;

            return SubmitResult::Dropped;
        }

        events_[tail_] = event;

        tail_ =
            (tail_ + 1) % QUEUE_CAPACITY;

        ++pending_;

        return SubmitResult::Queued;
    }

    bool InputQueue::try_pop(
        KeyEvent& event
    ) {
        sync::IrqSpinGuard guard(lock_);

        if (pending_ == 0) {
            return false;
        }

        event = events_[head_];

        head_ =
            (head_ + 1) % QUEUE_CAPACITY;

        --pending_;

        return true;
    }

    bool InputQueue::key_down(
        DeviceId device,
        Key key
    ) {
        if (!valid_key(key)) {
            return false;
        }

        sync::IrqSpinGuard guard(lock_);

        if (!valid_device_locked(device)) {
            return false;
        }

        const auto code =
            static_cast<uint8_t>(key);

        const uint8_t mask =
            static_cast<uint8_t>(
                1u << (code % 8)
            );

        return (
            keyboards_[device - 1].held[code / 8]
            & mask
        ) != 0;
    }

    Statistics InputQueue::statistics() {
		sync::IrqSpinGuard guard(lock_);

		return {
			generated_,
			dropped_,
			pending_,
			keyboard_count_,
			modifiers_,
			locks_
		};
	}

}