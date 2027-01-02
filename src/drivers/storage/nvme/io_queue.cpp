#include "io_queue.hpp"

#include "controller.hpp"
#include "admin.hpp"
#include "transport.hpp"
#include "identify.hpp"
#include "queue_negotiation.hpp"
#include "lifecycle.hpp"
#include "namespaces.hpp"


#include <kernel/sync/spinlock.hpp>
#include <kernel/time/clocksource.hpp>
#include <arch/x86_64/paging/tlb.hpp>
#include <lib/memory.hpp>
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

	static constinit kernel::sync::SpinLock
		read_locks[MAX_CONTROLLERS] {};

	static constexpr uint8_t NVM_READ_OPCODE = 0x02;

	static constexpr uint64_t IO_READ_TIMEOUT_NS =
		5'000'000'000ull;

	class ReadQueueGuard {
		kernel::sync::SpinLock& lock_;
		bool acquired_;

	public:
		explicit ReadQueueGuard(
			kernel::sync::SpinLock& lock
		)
			: lock_(lock),
			acquired_(lock_.try_lock()) {
		}

		~ReadQueueGuard() {
			if (acquired_) {
				lock_.unlock();
			}
		}

		bool acquired() const {
			return acquired_;
		}

		ReadQueueGuard(const ReadQueueGuard&) = delete;

		ReadQueueGuard& operator=(
			const ReadQueueGuard&
		) = delete;
	};

	void initialise_io_reads() {
		uint32_t ready = 0;
		uint32_t eligible = 0;

		for (uint32_t i = 0; i < count(); ++i) {
			IoQueue& queue = queues[i];

			if (queue.state != IoQueueState::Ready) {
				continue;
			}

			++eligible;

			const auto* admin = admin_at(i);

			if (!admin || !admin->dma.ready()) {
				kernel::KLog(
					kernel::LogLevel::Warn,
					"NVMe %u: DMA device unavailable",
					i
				);

				continue;
			}

			if (!queue.read_buffer.allocated()) {
				if (!memory::dma::allocate_page(
					queue.read_buffer,
					admin->dma
				)) {
					kernel::KLog(
						kernel::LogLevel::Warn,
						"NVMe %u: read buffer allocation failed",
						i
					);

					continue;
				}
			}

			++ready;

			kernel::KLog(
				kernel::LogLevel::Ok,
				"NVMe %u: read buffer ready; DMA=%016llx",
				i,
				static_cast<unsigned long long>(
					queue.read_buffer.device_address()
				)
			);
		}

		kernel::KLog(
			ready == eligible && ready != 0
				? kernel::LogLevel::Ok
				: kernel::LogLevel::Warn,
			"NVMe read transport: %u/%u controllers ready",
			ready,
			eligible
		);
	}

	static const NamespaceInfo* find_read_namespace(
		uint32_t controller_index,
		uint32_t nsid
	) {
		const auto* inventory =
			namespace_inventory(controller_index);

		if (!inventory || nsid == 0) {
			return nullptr;
		}

		for (uint32_t i = 0; i < inventory->count; ++i) {
			const auto& ns = inventory->entries[i];

			if (ns.nsid == nsid && ns.identified) {
				return &ns;
			}
		}

		return nullptr;
	}

	static bool io_read_controller_healthy(
		const Controller& controller
	) {
		const auto* csts =
			reinterpret_cast<volatile const uint32_t*>(
				controller.mmio_virtual + 0x1C
			);

		const uint32_t status = *csts;

		const bool ready =
			(status & (1u << 0)) != 0;

		const bool fatal =
			(status & (1u << 1)) != 0;

		return ready && !fatal;
	}

	static bool quarantine_read_queue(
		uint32_t controller_index,
		IoQueue& queue,
		const char* reason
	) {
		queue.state = IoQueueState::Quarantined;

		kernel::KLog(
			kernel::LogLevel::Error,
			"NVMe %u: I/O queue quarantined: %s",
			controller_index,
			reason
		);

		return false;
	}

	bool read_blocks(
		uint32_t controller_index,
		uint32_t nsid,
		uint64_t lba,
		uint32_t block_count,
		void* destination,
		size_t destination_size
	) {
		if (controller_index >= count() ||
			controller_index >= MAX_CONTROLLERS ||
			!destination ||
			block_count == 0) {
			return false;
		}

		// Prevent shutdown while this request is active.
		CommandGuard lifecycle;

		if (!lifecycle.entered()) {
			return false;
		}

		// Exclusive ownership of this controller's I/O queue.
		ReadQueueGuard guard(
			read_locks[controller_index]
		);

		if (!guard.acquired()) {
			return false;
		}

		IoQueue& queue = queues[controller_index];

		const auto* controller =
			controller_at(controller_index);

		if (!controller ||
			queue.state != IoQueueState::Ready ||
			queue.depth < 2 ||
			!queue.read_buffer.allocated()) {
			return false;
		}

		const auto* ns = find_read_namespace(
			controller_index,
			nsid
		);

		if (!ns ||
			!ns->io_compatible ||
			ns->block_size == 0 ||
			ns->metadata_bytes != 0 ||
			ns->protection_type != 0 ||
			ns->extended_lba) {
			return false;
		}

		// Validate the requested LBA range without overflow.
		if (lba >= ns->block_count ||
			static_cast<uint64_t>(block_count) >
				ns->block_count - lba) {
			return false;
		}

		// Single-page transfer restriction.
		if (block_count >
			IO_READ_MAX_BYTES / ns->block_size) {
			return false;
		}

		const size_t bytes =
			static_cast<size_t>(block_count) *
			ns->block_size;

		if (destination_size < bytes) {
			return false;
		}

		if (!kernel::time::healthy()) {
			return false;
		}

		if (!io_read_controller_healthy(*controller)) {
			return quarantine_read_queue(
				controller_index,
				queue,
				"Controller not ready"
			);
		}

		// Only one outstanding request is supported.
		if (queue.sq_head != queue.sq_tail) {
			return quarantine_read_queue(
				controller_index,
				queue,
				"Unexpected outstanding command"
			);
		}

		const uint64_t dma_address =
			queue.read_buffer.device_address();

		if (dma_address == 0 ||
			(dma_address & 0xFFFull) != 0) {
			return false;
		}

		// Fill the transfer area with a recognisable value.
		memset(
			queue.read_buffer.data(),
			0xA5,
			bytes
		);

		auto* submissions =
			static_cast<Submission*>(
				queue.submission.data()
			);

		auto* completions =
			static_cast<volatile Completion*>(
				queue.completion.data()
			);

		auto* sq_doorbell =
			reinterpret_cast<volatile uint32_t*>(
				queue.sq_doorbell
			);

		auto* cq_doorbell =
			reinterpret_cast<volatile uint32_t*>(
				queue.cq_doorbell
			);

		const uint16_t cid = queue.next_cid++;

		// Construct the NVM Read command.
		Submission command {};

		command.cdw0 =
			NVM_READ_OPCODE |
			(static_cast<uint32_t>(cid) << 16);

		command.nsid = nsid;

		command.prp1 = dma_address;
		command.prp2 = 0;

		command.cdw10 =
			static_cast<uint32_t>(lba);

		command.cdw11 =
			static_cast<uint32_t>(lba >> 32);

		command.cdw12 = block_count - 1u;

		// Publish the command into the submission queue.
		submissions[queue.sq_tail] = command;

		const uint16_t next_tail =
			static_cast<uint16_t>(
				(queue.sq_tail + 1u) % queue.depth
			);

		queue.sq_tail = next_tail;

		const uint64_t start =
			kernel::time::monotonic_ns();

		// Ensure the DMA-visible command is published
		// before notifying the controller.
		asm volatile("mfence" ::: "memory");

		*sq_doorbell = queue.sq_tail;

		// Wait for the corresponding completion.
		for (;;) {
			if (!io_read_controller_healthy(*controller)) {
				return quarantine_read_queue(
					controller_index,
					queue,
					"Controller failed during read"
				);
			}

			volatile Completion& entry =
				completions[queue.cq_head];

			const uint16_t status = entry.status;

			const bool phase =
				(status & 1u) != 0;

			if (phase == queue.cq_phase) {
				// Acquire DMA-visible completion and data.
				asm volatile("mfence" ::: "memory");

				const uint16_t completed_cid =
					entry.cid;

				const uint16_t completed_sq =
					entry.sq_id;

				const uint16_t completed_head =
					entry.sq_head;

				if (completed_cid != cid ||
					completed_sq != IO_QUEUE_ID ||
					completed_head != next_tail) {
					return quarantine_read_queue(
						controller_index,
						queue,
						"Unexpected I/O completion"
					);
				}

				queue.sq_head = completed_head;

				++queue.cq_head;

				if (queue.cq_head == queue.depth) {
					queue.cq_head = 0;
					queue.cq_phase = !queue.cq_phase;
				}

				// Return the consumed CQ entry to the SSD.
				asm volatile("mfence" ::: "memory");

				*cq_doorbell = queue.cq_head;

				const uint8_t status_code =
					static_cast<uint8_t>(
						(status >> 1) & 0xFFu
					);

				const uint8_t status_type =
					static_cast<uint8_t>(
						(status >> 9) & 0x07u
					);

				if (status_code != 0 ||
					status_type != 0) {
					kernel::KLog(
						kernel::LogLevel::Warn,
						"NVMe %u: read failed SCT=%u SC=%02x",
						controller_index,
						static_cast<unsigned>(status_type),
						static_cast<unsigned>(status_code)
					);

					return false;
				}

				// The command completed successfully.
				// Copy from DMA memory into the caller's buffer.
				memcpy(
					destination,
					queue.read_buffer.data(),
					bytes
				);

				return true;
			}

			const uint64_t now =
				kernel::time::monotonic_ns();

			if (!kernel::time::healthy()) {
				return quarantine_read_queue(
					controller_index,
					queue,
					"Clocksource failure during read"
				);
			}

			if (now - start >= IO_READ_TIMEOUT_NS) {
				return quarantine_read_queue(
					controller_index,
					queue,
					"I/O read timed out"
				);
			}

			x86_64::tlb::poll_pending();

			asm volatile("pause" ::: "memory");
		}
	}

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

	void test_read_lba0() {
		static uint8_t buffer[IO_READ_MAX_BYTES] {};

		static constexpr char test_marker[] =
			"SISYPHUS-NVME-READ-TEST";

		for (uint32_t i = 0; i < count(); ++i) {
			const auto* inventory =
				namespace_inventory(i);

			if (!inventory ||
				queues[i].state != IoQueueState::Ready ||
				!queues[i].read_buffer.allocated()) {
				continue;
			}

			for (uint32_t n = 0;
				n < inventory->count;
				++n) {
				const auto& ns =
					inventory->entries[n];

				if (!ns.identified ||
					!ns.io_compatible ||
					ns.block_size == 0 ||
					ns.block_size > sizeof(buffer)) {
					continue;
				}

				memset(buffer, 0xCC, sizeof(buffer));

				kernel::KLog(
					kernel::LogLevel::Info,
					"NVMe %u NSID=%u: reading LBA 0",
					i,
					ns.nsid
				);

				if (!read_blocks(
					i,
					ns.nsid,
					0,
					1,
					buffer,
					sizeof(buffer)
				)) {
					kernel::KLog(
						kernel::LogLevel::Warn,
						"NVMe %u NSID=%u: LBA 0 read failed",
						i,
						ns.nsid
					);

					continue;
				}

				kernel::KLog(
					kernel::LogLevel::Ok,
					"NVMe %u NSID=%u: read %u bytes from LBA 0",
					i,
					ns.nsid,
					static_cast<unsigned>(ns.block_size)
				);

				uint32_t nonzero = 0;

				for (uint32_t b = 0;
					b < ns.block_size;
					++b) {
					if (buffer[b] != 0) {
						++nonzero;
					}
				}

				kernel::KLog(
					kernel::LogLevel::Info,
					"  Nonzero bytes: %u/%u",
					nonzero,
					static_cast<unsigned>(ns.block_size)
				);

				if (ns.block_size >= 512) {
					const bool signature =
						buffer[510] == 0x55 &&
						buffer[511] == 0xAA;

					kernel::KLog(
						kernel::LogLevel::Info,
						"  MBR signature: %s",
						signature
							? "Present"
							: "Absent"
					);
				}

				if (ns.block_size >= sizeof(test_marker) - 1 &&
					memcmp(
						buffer,
						test_marker,
						sizeof(test_marker) - 1
					) == 0) {
					kernel::KLog(
						kernel::LogLevel::Ok,
						"  NVMe test image marker verified"
					);
				}
			}
		}
	}

}