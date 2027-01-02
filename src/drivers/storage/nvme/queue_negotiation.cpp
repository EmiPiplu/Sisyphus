#include "queue_negotiation.hpp"

#include "controller.hpp"
#include "admin.hpp"
#include "transport.hpp"
#include "identify.hpp"

#include <kernel/log/log.hpp>

namespace drivers::nvme {

    static constexpr uint32_t ADMIN_SET_FEATURES = 0x09;

    static constexpr uint32_t FEATURE_NUMBER_OF_QUEUES = 0x07;

    static constexpr uint32_t REQUESTED_SUBMISSION_QUEUES = 1;
    static constexpr uint32_t REQUESTED_COMPLETION_QUEUES = 1;

    static_assert(REQUESTED_SUBMISSION_QUEUES == 1);
    static_assert(REQUESTED_COMPLETION_QUEUES == 1);

    static constinit QueueAllocation allocations[
        MAX_CONTROLLERS
    ] {};

    static bool negotiate_controller(uint32_t index) {
        QueueAllocation& allocation = allocations[index];

        if (allocation.attempted) {
            return allocation.ready;
        }

        allocation.attempted = true;

        Submission command {};

        command.cdw0 = ADMIN_SET_FEATURES;

        command.cdw10 = FEATURE_NUMBER_OF_QUEUES;

        command.cdw11 =
            ((REQUESTED_COMPLETION_QUEUES - 1) << 16) |
             (REQUESTED_SUBMISSION_QUEUES - 1);

        kernel::KLog(
            kernel::LogLevel::Info,
            "NVMe %u: requesting %u I/O SQ, %u I/O CQ",
            index,
            REQUESTED_SUBMISSION_QUEUES,
            REQUESTED_COMPLETION_QUEUES
        );

        Completion completion {};

        if (!submit_admin(index, command, completion)) {
            kernel::KLog(
                kernel::LogLevel::Warn,
                "NVMe %u: queue negotiation transport failed",
                index
            );

            return false;
        }

        if (!completion.success()) {
            kernel::KLog(
                kernel::LogLevel::Warn,
                "NVMe %u: queue negotiation rejected; "
                "SCT=%u SC=%u",
                index,
                static_cast<unsigned>(
                    completion.status_type()
                ),
                static_cast<unsigned>(
                    completion.status_code()
                )
            );

            return false;
        }

        const uint32_t submission_count =
            (completion.result & 0xFFFFu) + 1u;

        const uint32_t completion_count =
            ((completion.result >> 16) & 0xFFFFu) + 1u;

        if (submission_count > 65535u ||
            completion_count > 65535u) {
            kernel::KLog(
                kernel::LogLevel::Warn,
                "NVMe %u: invalid queue allocation result=%08x",
                index,
                completion.result
            );

            return false;
        }

        allocation.submission_count = submission_count;
        allocation.completion_count = completion_count;
        allocation.ready = true;

        kernel::KLog(
            kernel::LogLevel::Ok,
            "NVMe %u: allocated %u I/O SQ, %u I/O CQ",
            index,
            submission_count,
            completion_count
        );

        return true;
    }

    void negotiate_io_queues() {
        uint32_t eligible = 0;
        uint32_t ready = 0;

        for (uint32_t index = 0;
             index < count() && index < MAX_CONTROLLERS;
             ++index) {

            const AdminQueue* admin = admin_at(index);

            if (admin == nullptr ||
                admin->state != AdminState::Ready) {
                continue;
            }

            if (identity_at(index) == nullptr) {
                continue;
            }

            ++eligible;

            if (negotiate_controller(index)) {
                ++ready;
            }
        }

        kernel::KLog(
            ready == eligible && eligible != 0
                ? kernel::LogLevel::Ok
                : kernel::LogLevel::Warn,
            "NVMe I/O queue negotiation: "
            "%u/%u controllers ready",
            ready,
            eligible
        );
    }

    const QueueAllocation* queue_allocation_at(
        uint32_t index
    ) {
        if (index >= count() ||
            index >= MAX_CONTROLLERS) {
            return nullptr;
        }

        if (!allocations[index].ready) {
            return nullptr;
        }

        return &allocations[index];
    }

}