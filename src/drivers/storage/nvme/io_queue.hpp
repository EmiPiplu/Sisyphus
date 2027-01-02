#pragma once

#include <stdint.h>
#include <stddef.h>
#include <memory/dma.hpp>

namespace boot {
    struct BootSnapshot;
}

namespace drivers::nvme {

    inline constexpr uint16_t IO_QUEUE_ID = 1;
    inline constexpr uint16_t IO_QUEUE_MAX_DEPTH = 64;

	enum class IoQueueState : uint8_t {
		NotAttempted,
		Preparing,
		Failed,
		Quarantined,
		Ready,
		Stopping,
		Stopped
	};

    struct IoQueue {
        IoQueueState state =
            IoQueueState::NotAttempted;

        memory::dma::Page submission;
        memory::dma::Page completion;

        uint16_t depth = 0;

        uint64_t sq_doorbell = 0;
        uint64_t cq_doorbell = 0;

        uint16_t sq_head = 0;
        uint16_t sq_tail = 0;

        uint16_t cq_head = 0;
        bool cq_phase = true;

        uint16_t next_cid = 0;

        bool completion_created = false;
        bool submission_created = false;

		memory::dma::Page read_buffer;
    };

	inline constexpr size_t IO_READ_MAX_BYTES = 4096;

	void initialise_io_reads();

	bool read_blocks(
		uint32_t controller_index,
		uint32_t nsid,
		uint64_t lba,
		uint32_t block_count,
		void* destination,
		size_t destination_size
	);

	void test_read_lba0();

    void create_io_queues(
        const boot::BootSnapshot& snapshot
    );

    const IoQueue* io_queue_at(uint32_t index);

	bool delete_io_queues(uint32_t index);

}