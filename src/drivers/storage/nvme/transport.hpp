#pragma once

#include "admin.hpp"
#include <stddef.h>

namespace drivers::nvme {

    struct Submission {
        uint32_t cdw0;
        uint32_t nsid;

        uint64_t reserved;
        uint64_t mptr;

        uint64_t prp1;
        uint64_t prp2;

        uint32_t cdw10;
        uint32_t cdw11;
        uint32_t cdw12;
        uint32_t cdw13;
        uint32_t cdw14;
        uint32_t cdw15;
    };

    struct Completion {
        uint32_t result;
        uint32_t reserved;

        uint16_t sq_head;
        uint16_t sq_id;

        uint16_t cid;
        uint16_t status;

        constexpr uint8_t status_code() const {
            return uint8_t((status >> 1) & 0xFF);
        }

        constexpr uint8_t status_type() const {
            return uint8_t((status >> 9) & 7);
        }

        constexpr bool success() const {
            return status_type() == 0 &&
                   status_code() == 0;
        }
    };

    static_assert(sizeof(Submission) == 64);
    static_assert(offsetof(Submission, prp1) == 24);
    static_assert(offsetof(Submission, cdw10) == 40);

    static_assert(sizeof(Completion) == 16);
    static_assert(offsetof(Completion, status) == 14);

    bool prepare_admin_transport(
        const boot::BootSnapshot& snapshot,
        uint32_t index
    );

    // BSP boot only; exactly one outstanding command.
    //
    // True indicates a matching completion was received,
    // not necessarily that the command succeeded.
    //
    // Referenced DMA buffers must remain allocated if
    // transport fails, until safe recovery is established.
    bool submit_admin(
        uint32_t index,
        Submission command,
        Completion& out
    );

	bool submit_admin_teardown(
		uint32_t index,
		Submission command,
		Completion& out
	);

}