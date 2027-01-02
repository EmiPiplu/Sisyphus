#include "io_queue.hpp"

#include "controller.hpp"
#include "admin.hpp"
#include "transport.hpp"
#include "identify.hpp"
#include "queue_negotiation.hpp"
#include "lifecycle.hpp"

#include <arch/x86_64/paging/paging.hpp>
#include <kernel/log/log.hpp>

namespace drivers::nvme {

    static constexpr uint32_t ADMIN_CREATE_SQ = 0x01;
    static constexpr uint32_t ADMIN_CREATE_CQ = 0x05;

    static constexpr uint64_t DOORBELL_BASE = 0x1000;

    static_assert(sizeof(Submission) == 64);
    static_assert(sizeof(Completion) == 16);

    static_assert(
        IO_QUEUE_MAX_DEPTH * sizeof(Submission) <= 4096
    );

    static_assert(
        IO_QUEUE_MAX_DEPTH * sizeof(Completion) <= 4096
    );

    static constinit IoQueue queues[
        MAX_CONTROLLERS
    ] {};

    static bool map_io_doorbell(
        const boot::BootSnapshot& snapshot,
        const Controller& controller,
        uint64_t offset,
        uint64_t& result
    ) {
        if (offset >
            UINT64_MAX - controller.mmio_physical) {
            return false;
        }

        const uint64_t address =
            controller.mmio_physical + offset;

        if (address & 3u) {
            return false;
        }

        uint64_t page = 0;

        if (!x86_64::paging::map_mmio_page(
                snapshot,
                address & ~0xFFFull,
                page
            )) {
            return false;
        }

        result = page + (address & 0xFFFu);

        return true;
    }

    static bool release_unpublished(
        IoQueue& queue
    ) {
        const bool sq_released =
            memory::dma::release_page(
                queue.submission
            );

        const bool cq_released =
            memory::dma::release_page(
                queue.completion
            );

        queue.state =
            sq_released && cq_released
                ? IoQueueState::Failed
                : IoQueueState::Quarantined;

        return sq_released && cq_released;
    }

    static bool create_completion_queue(
        uint32_t index,
        IoQueue& queue
    ) {
        Submission command {};

        command.cdw0 = ADMIN_CREATE_CQ;

        command.prp1 =
            queue.completion.device_address();

        command.cdw10 =
            ((uint32_t(queue.depth) - 1u) << 16) |
            IO_QUEUE_ID;

        // Physically contiguous.
        // Interrupts disabled.
        command.cdw11 = 1u;

        Completion completion {};

        if (!submit_admin(
                index,
                command,
                completion
            )) {

            kernel::KLog(
                kernel::LogLevel::Error,
                "NVMe %u: Create I/O CQ transport failed",
                index
            );

            return false;
        }

        if (!completion.success()) {
            kernel::KLog(
                kernel::LogLevel::Error,
                "NVMe %u: Create I/O CQ rejected; "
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

        queue.completion_created = true;

        kernel::KLog(
            kernel::LogLevel::Ok,
            "NVMe %u: I/O CQ %u created; depth=%u",
            index,
            static_cast<unsigned>(IO_QUEUE_ID),
            static_cast<unsigned>(queue.depth)
        );

        return true;
    }

    static bool create_submission_queue(
        uint32_t index,
        IoQueue& queue
    ) {
        Submission command {};

        command.cdw0 = ADMIN_CREATE_SQ;

        command.prp1 =
            queue.submission.device_address();

        command.cdw10 =
            ((uint32_t(queue.depth) - 1u) << 16) |
            IO_QUEUE_ID;

        // Physically contiguous.
        // Associated with completion queue 1.
        command.cdw11 =
            (uint32_t(IO_QUEUE_ID) << 16) | 1u;

        Completion completion {};

        if (!submit_admin(
                index,
                command,
                completion
            )) {

            kernel::KLog(
                kernel::LogLevel::Error,
                "NVMe %u: Create I/O SQ transport failed",
                index
            );

            return false;
        }

        if (!completion.success()) {
            kernel::KLog(
                kernel::LogLevel::Error,
                "NVMe %u: Create I/O SQ rejected; "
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

        queue.submission_created = true;

        kernel::KLog(
            kernel::LogLevel::Ok,
            "NVMe %u: I/O SQ %u created; CQ=%u depth=%u",
            index,
            static_cast<unsigned>(IO_QUEUE_ID),
            static_cast<unsigned>(IO_QUEUE_ID),
            static_cast<unsigned>(queue.depth)
        );

        return true;
    }

    static bool create_controller_queues(
        const boot::BootSnapshot& snapshot,
        uint32_t index
    ) {
        IoQueue& queue = queues[index];

        if (queue.state != IoQueueState::NotAttempted) {
            return queue.state == IoQueueState::Ready;
        }

        const Controller* controller =
            controller_at(index);

        const AdminQueue* admin =
            admin_at(index);

        const ControllerIdentity* identity =
            identity_at(index);

        const QueueAllocation* allocation =
            queue_allocation_at(index);

        if (controller == nullptr ||
            admin == nullptr ||
            identity == nullptr ||
            allocation == nullptr ||
            admin->state != AdminState::Ready ||
            !admin->dma.ready() ||
            allocation->submission_count < IO_QUEUE_ID ||
            allocation->completion_count < IO_QUEUE_ID) {

            return false;
        }

        queue.state = IoQueueState::Preparing;

        // Check support for 64-byte submissions
        // and 16-byte completions.
        const unsigned sqes_min = identity->sqes & 0xFu;
        const unsigned sqes_max = identity->sqes >> 4;

        const unsigned cqes_min = identity->cqes & 0xFu;
        const unsigned cqes_max = identity->cqes >> 4;

        if (sqes_min > 6 || sqes_max < 6 ||
            cqes_min > 4 || cqes_max < 4) {

            kernel::KLog(
                kernel::LogLevel::Warn,
                "NVMe %u: unsupported I/O queue entry sizes",
                index
            );

            queue.state = IoQueueState::Failed;

            return false;
        }

        uint32_t depth =
            controller->capabilities.max_queue_entries();

        if (depth > IO_QUEUE_MAX_DEPTH) {
            depth = IO_QUEUE_MAX_DEPTH;
        }

        if (depth < 2) {
            queue.state = IoQueueState::Failed;

            return false;
        }

        queue.depth = static_cast<uint16_t>(depth);

        const uint64_t stride =
            controller->capabilities.doorbell_stride();

        const uint64_t sq_offset =
            DOORBELL_BASE +
            (2ull * IO_QUEUE_ID * stride);

        const uint64_t cq_offset =
            DOORBELL_BASE +
            ((2ull * IO_QUEUE_ID + 1ull) * stride);

        if (!map_io_doorbell(
                snapshot,
                *controller,
                sq_offset,
                queue.sq_doorbell
            ) ||
            !map_io_doorbell(
                snapshot,
                *controller,
                cq_offset,
                queue.cq_doorbell
            )) {

            kernel::KLog(
                kernel::LogLevel::Error,
                "NVMe %u: I/O doorbell mapping failed",
                index
            );

            queue.state = IoQueueState::Failed;

            return false;
        }

        if (!memory::dma::allocate_page(
                queue.completion,
                admin->dma
            ) ||
            !memory::dma::allocate_page(
                queue.submission,
                admin->dma
            )) {

            kernel::KLog(
                kernel::LogLevel::Error,
                "NVMe %u: I/O queue allocation failed",
                index
            );

            release_unpublished(queue);

            return false;
        }

        queue.sq_head = 0;
        queue.sq_tail = 0;
        queue.cq_head = 0;
        queue.cq_phase = true;
        queue.next_cid = 0;

        // Ensure initialized DMA memory is visible
        // before publishing its address.
        asm volatile("mfence" ::: "memory");

        if (!create_completion_queue(index, queue) ||
            !create_submission_queue(index, queue)) {

            // At least one queue creation command may
            // have reached hardware. Do not free memory.
            queue.state = IoQueueState::Quarantined;

            kernel::KLog(
                kernel::LogLevel::Error,
                "NVMe %u: I/O queues quarantined; "
                "DMA pages retained",
                index
            );

            return false;
        }

        queue.state = IoQueueState::Ready;

        kernel::KLog(
            kernel::LogLevel::Ok,
            "NVMe %u: I/O queue pair ready (polled)",
            index
        );

        kernel::KLog(
            kernel::LogLevel::Info,
            "  SQ=%016llx CQ=%016llx",
            static_cast<unsigned long long>(
                queue.submission.device_address()
            ),
            static_cast<unsigned long long>(
                queue.completion.device_address()
            )
        );

        kernel::KLog(
            kernel::LogLevel::Info,
            "  SQDB=+%08llx CQDB=+%08llx",
            static_cast<unsigned long long>(sq_offset),
            static_cast<unsigned long long>(cq_offset)
        );

        return true;
    }

    void create_io_queues(
        const boot::BootSnapshot& snapshot
    ) {
        uint32_t eligible = 0;
        uint32_t ready = 0;

        for (uint32_t index = 0;
             index < count() && index < MAX_CONTROLLERS;
             ++index) {

            if (queue_allocation_at(index) == nullptr) {
                continue;
            }

            ++eligible;

            if (create_controller_queues(
                    snapshot,
                    index
                )) {
                ++ready;
            }
        }

        kernel::KLog(
            ready == eligible && eligible != 0
                ? kernel::LogLevel::Ok
                : kernel::LogLevel::Warn,
            "NVMe I/O queues: %u/%u controllers ready",
            ready,
            eligible
        );
    }

	static bool delete_queue(
		uint32_t index,
		uint32_t opcode
	) {
		Submission command {};

		command.cdw0 = opcode;
		command.cdw10 = IO_QUEUE_ID;

		Completion completion {};

		if (!submit_admin_teardown(
				index,
				command,
				completion
			)) {
			kernel::KLog(
				kernel::LogLevel::Error,
				"NVMe %u: queue deletion transport failed",
				index
			);

			return false;
		}

		if (!completion.success()) {
			kernel::KLog(
				kernel::LogLevel::Error,
				"NVMe %u: queue deletion rejected; "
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

		return true;
	}

	bool delete_io_queues(uint32_t index) {
		if (index >= count() ||
			index >= MAX_CONTROLLERS ||
			!shutdown_admin_allowed()) {

			return false;
		}

		IoQueue& queue = queues[index];

		if (queue.state == IoQueueState::NotAttempted ||
			queue.state == IoQueueState::Failed ||
			queue.state == IoQueueState::Stopped) {

			return true;
		}

		if (queue.state != IoQueueState::Ready) {
			kernel::KLog(
				kernel::LogLevel::Error,
				"NVMe %u: I/O queue ownership uncertain",
				index
			);

			return false;
		}

		if (queue.sq_head != queue.sq_tail) {
			kernel::KLog(
				kernel::LogLevel::Error,
				"NVMe %u: outstanding I/O submissions",
				index
			);

			return false;
		}

		queue.state = IoQueueState::Stopping;

		// Delete the submission queue first.
		if (queue.submission_created) {
			if (!delete_queue(index, 0x00)) {
				queue.state = IoQueueState::Quarantined;

				return false;
			}

			queue.submission_created = false;

			kernel::KLog(
				kernel::LogLevel::Ok,
				"NVMe %u: I/O SQ %u deleted",
				index,
				static_cast<unsigned>(IO_QUEUE_ID)
			);
		}

		// The completion queue is no longer
		// associated with an active submission queue.
		if (queue.completion_created) {
			if (!delete_queue(index, 0x04)) {
				queue.state = IoQueueState::Quarantined;

				return false;
			}

			queue.completion_created = false;

			kernel::KLog(
				kernel::LogLevel::Ok,
				"NVMe %u: I/O CQ %u deleted",
				index,
				static_cast<unsigned>(IO_QUEUE_ID)
			);
		}

		queue.state = IoQueueState::Stopped;

		return true;
	}

    const IoQueue* io_queue_at(uint32_t index) {
        if (index >= count() ||
            index >= MAX_CONTROLLERS) {
            return nullptr;
        }

        return &queues[index];
    }

}