#pragma once

#include "controller.hpp"
#include <memory/dma.hpp>

namespace drivers::nvme {

    enum class AdminState : uint8_t {
        NotAttempted,
        Failed,
        Quarantined,
        Ready
    };

    struct AdminQueue {
        AdminState state = AdminState::NotAttempted;

        memory::dma::Device dma {};

        memory::dma::Page submission {};
        memory::dma::Page completion {};

        uint16_t depth = 0;

        const char* detail = "Not attempted";
    };

    // BSP only; one attempt per boot.
    void initialise_admin_queues();

    const AdminQueue* admin_at(uint32_t index);

}