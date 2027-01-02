#pragma once

#include "controller.hpp"

namespace drivers::nvme {

    struct ControllerIdentity {
        bool valid = false;

        uint16_t vendor = 0;
        uint16_t subsystem_vendor = 0;

        char serial[21] {};
        char model[41] {};
        char firmware[9] {};

        uint8_t mdts = 0;
        uint16_t controller_id = 0;

        uint8_t sqes = 0;
        uint8_t cqes = 0;

        uint32_t nn = 0;
		uint32_t rtd3e_us = 0;
    };

    void identify_controllers(
        const boot::BootSnapshot& snapshot
    );

    const ControllerIdentity* identity_at(
        uint32_t index
    );

}