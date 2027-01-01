#pragma once

#include <stddef.h>
#include <stdint.h>

namespace storage::block {

    inline constexpr size_t MAX_DEVICES = 32;
    inline constexpr size_t NAME_CAPACITY = 32;
    inline constexpr uint32_t MAX_BLOCK_SIZE = 4096;

    enum class Result : uint8_t {
        Ok,
        InvalidArgument,
        OutOfRange,
        IoError
    };

    using Read = Result (*)(
        void* context,
        uint64_t lba,
        uint32_t blocks,
        void* buffer
    );

    struct Device {
        char name[NAME_CAPACITY]{};

        uint32_t block_size = 0;
        uint32_t max_blocks_per_read = 0;

        uint64_t block_count = 0;

        Read read = nullptr;
        void* context = nullptr;
    };

    // BSP-only registration.
    // Context must outlive the device.
    // Registered descriptors never move.
    const Device* register_device(
        const Device& device
    );

    // Publish the immutable inventory.
    // No hotplug yet.
    void seal();

    size_t count();

    const Device* at(size_t index);

    uint64_t size_bytes(const Device& device);

    // A successful read fills the entire requested buffer.
    //
    // Callers must provide enough writable,
    // CPU-accessible memory.
    //
    // A failing read may have modified part of the buffer.
    //
    // Drivers own DMA buffers, timeout handling
    // and concurrency.
    Result read_blocks(
        const Device& device,
        uint64_t lba,
        uint64_t blocks,
        void* buffer
    );

    // Strict byte range.
    // Unlike VFS, does not clamp to EOF.
    Result read_bytes(
        const Device& device,
        uint64_t offset,
        void* buffer,
        size_t count
    );

}