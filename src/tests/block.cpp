#include "selftest.hpp"

#include <storage/block.hpp>
#include <lib/memory.hpp>
#include <kernel/log/log.hpp>
#include <kernel/panic/panic.hpp>

namespace selftest {

    namespace {

        namespace blk = storage::block;

        constexpr size_t SECTOR_SIZE = 512;
        constexpr size_t SECTORS = 8;

        uint8_t image[SECTOR_SIZE * SECTORS]{};

        uint8_t pattern(size_t offset) {
            return uint8_t(
                offset + offset / SECTOR_SIZE
            );
        }

        blk::Result ram_read(
            void*,
            uint64_t lba,
            uint32_t blocks,
            void* buffer
        ) {
            // Deliberately support only one sector
            // per request to test transfer splitting.

            if (!buffer ||
                blocks != 1 ||
                lba >= SECTORS) {

                return blk::Result::IoError;
            }

            memcpy(
                buffer,
                image + size_t(lba) * SECTOR_SIZE,
                SECTOR_SIZE
            );

            return blk::Result::Ok;
        }

        void require(bool condition) {
            if (!condition) {
                kernel::panic(
                    "Block device self-test failed"
                );
            }
        }

    }

    void block_devices() {
        for (size_t i = 0; i < sizeof(image); ++i) {
            image[i] = pattern(i);
        }

        const auto* ram = blk::register_device({
            "ram0",
            SECTOR_SIZE,
            1,
            SECTORS,
            ram_read,
            nullptr
        });

        require(ram != nullptr);

        require(
            blk::size_bytes(*ram) == sizeof(image)
        );

        // Duplicate device registration must fail.

        require(!blk::register_device(*ram));

        uint8_t buffer[2 * SECTOR_SIZE]{};

        // Multi-block request must be divided into
        // individual read operations.

        require(
            blk::read_blocks(
                *ram, 1, 2, buffer
            ) == blk::Result::Ok
        );

        for (size_t i = 0; i < sizeof(buffer); ++i) {
            require(
                buffer[i] == pattern(SECTOR_SIZE + i)
            );
        }

        // Partial head, full middle block, partial tail.

        constexpr size_t OFFSET = 510;

        require(
            blk::read_bytes(
                *ram,
                OFFSET,
                buffer,
                sizeof(buffer)
            ) == blk::Result::Ok
        );

        for (size_t i = 0; i < sizeof(buffer); ++i) {
            require(
                buffer[i] == pattern(OFFSET + i)
            );
        }

        // Reject a read extending past the final sector.

        require(
            blk::read_blocks(
                *ram, SECTORS - 1, 2, buffer
            ) == blk::Result::OutOfRange
        );

        require(
            blk::read_bytes(
                *ram, sizeof(image) - 1, buffer, 2
            ) == blk::Result::OutOfRange
        );

        // Reject overflowing LBA ranges.

        require(
            blk::read_blocks(
                *ram, UINT64_MAX, 1, buffer
            ) == blk::Result::OutOfRange
        );

        // Empty read at the end of the device is valid.

        require(
            blk::read_bytes(
                *ram, sizeof(image), nullptr, 0
            ) == blk::Result::Ok
        );

        require(
            blk::read_blocks(
                *ram, 0, 1, nullptr
            ) == blk::Result::InvalidArgument
        );

        // Reject impossible device capacities.

        auto invalid = *ram;

        invalid.block_count = UINT64_MAX;

        require(!blk::size_bytes(invalid));

        kernel::KLog(
            kernel::LogLevel::Ok,
            "Block self-test passed: ram0, %u sectors of %u bytes",
            unsigned(SECTORS),
            unsigned(SECTOR_SIZE)
        );
    }

}