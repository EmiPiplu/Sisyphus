#pragma once

#include <stddef.h>
#include <stdint.h>

namespace drivers::usb::xhci {

    struct alignas(16) Trb {
        uint64_t parameter;
        uint32_t status;
        uint32_t control;
    };

    static_assert(sizeof(Trb) == 16);
    static_assert(alignof(Trb) == 16);
    static_assert(offsetof(Trb, control) == 12);

	enum class TrbType : uint8_t {
		Normal = 1,
		SetupStage = 2,
		DataStage = 3,
		StatusStage = 4,
		Link = 6,

		EnableSlot = 9,
		DisableSlot = 10,
		AddressDevice = 11,
		ConfigureEndpoint = 12,

		EvaluateContext = 13,
		ResetEndpoint = 14,
		StopEndpoint = 15,

		NoOpCommand = 23,

		TransferEvent = 32,
		CommandCompletion = 33,
		PortStatusChange = 34
	};

    inline constexpr uint32_t TRB_CYCLE =
        1u << 0;

    inline constexpr uint32_t TRB_TOGGLE_CYCLE =
        1u << 1;

    constexpr uint32_t trb_type_bits(
        TrbType type
    ) {
        return static_cast<uint32_t>(type) << 10;
    }

    constexpr TrbType trb_type(
        uint32_t control
    ) {
        return static_cast<TrbType>(
            (control >> 10) & 0x3Fu
        );
    }

    constexpr bool trb_cycle(
        uint32_t control
    ) {
        return (control & TRB_CYCLE) != 0;
    }

    static_assert(
        trb_type(trb_type_bits(TrbType::Link))
            == TrbType::Link
    );

}