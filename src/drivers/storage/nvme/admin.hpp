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

        // Polled command transport.
        uint64_t sq_doorbell = 0;
        uint64_t cq_doorbell = 0;

        uint16_t sq_tail = 0;
        uint16_t cq_head = 0;

        uint16_t next_cid = 1;

        bool cq_phase = true;
        bool in_flight = false;

        memory::dma::Page scratch {};
    };

    void initialise_admin_queues();

    AdminQueue* admin_at(uint32_t index);

}