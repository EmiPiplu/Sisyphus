#include "block.hpp"

#include <lib/memory.hpp>
#include <lib/string.hpp>

namespace storage::block {

    namespace {

        constinit Device devices[MAX_DEVICES]{};
        constinit size_t used = 0;
        constinit bool sealed = false;

        bool valid_name(const Device& device) {
            if (!device.name[0]) {
                return false;
            }

            for (size_t i = 0; i < NAME_CAPACITY; ++i) {
                const char c = device.name[i];

                if (!c) {
                    return true;
                }

                if (!((c >= 'a' && c <= 'z') ||
                      (c >= 'A' && c <= 'Z') ||
                      (c >= '0' && c <= '9') ||
                      c == '_' || c == '-')) {

                    return false;
                }
            }

            return false;
        }

    }

    uint64_t size_bytes(const Device& device) {
        const uint32_t size = device.block_size;

        if (size < 512 ||
            size > MAX_BLOCK_SIZE ||
            (size & (size - 1)) ||
            !device.block_count ||
            device.block_count > UINT64_MAX / size) {

            return 0;
        }

        return device.block_count * size;
    }

    const Device* register_device(
        const Device& device
    ) {
        if (__atomic_load_n(
                &sealed,
                __ATOMIC_ACQUIRE
            ) ||
            used == MAX_DEVICES ||
            !valid_name(device) ||
            !size_bytes(device) ||
            !device.read ||
            !device.max_blocks_per_read) {

            return nullptr;
        }

        for (size_t i = 0; i < used; ++i) {
            if (strcmp(
                    devices[i].name,
                    device.name
                ) == 0) {

                return nullptr;
            }
        }

        devices[used] = device;

        return &devices[used++];
    }

    void seal() {
        __atomic_store_n(
            &sealed,
            true,
            __ATOMIC_RELEASE
        );
    }

    size_t count() {
        return __atomic_load_n(
            &sealed,
            __ATOMIC_ACQUIRE
        ) ? used : 0;
    }

    const Device* at(size_t index) {
        return index < count()
            ? &devices[index]
            : nullptr;
    }

    Result read_blocks(
        const Device& device,
        uint64_t lba,
        uint64_t blocks,
        void* buffer
    ) {
        if (!size_bytes(device) ||
            !device.read ||
            !device.max_blocks_per_read ||
            (!buffer && blocks) ||
            blocks > SIZE_MAX / device.block_size) {

            return Result::InvalidArgument;
        }

        if (lba > device.block_count ||
            blocks > device.block_count - lba) {

            return Result::OutOfRange;
        }

        auto* out = static_cast<uint8_t*>(buffer);

        while (blocks) {
            const uint32_t chunk =
                blocks > device.max_blocks_per_read
                    ? device.max_blocks_per_read
                    : uint32_t(blocks);

            const auto result = device.read(
                device.context,
                lba,
                chunk,
                out
            );

            if (result != Result::Ok) {
                return result;
            }

            lba += chunk;
            blocks -= chunk;

            out += size_t(chunk) * device.block_size;
        }

        return Result::Ok;
    }

    Result read_bytes(
        const Device& device,
        uint64_t offset,
        void* buffer,
        size_t count
    ) {
        const uint64_t capacity =
            size_bytes(device);

        if (!capacity ||
            !device.read ||
            !device.max_blocks_per_read ||
            (!buffer && count)) {

            return Result::InvalidArgument;
        }

        if (offset > capacity ||
            count > capacity - offset) {

            return Result::OutOfRange;
        }

        const uint32_t size =
            device.block_size;

        auto* out = static_cast<uint8_t*>(buffer);

        alignas(16) uint8_t scratch[MAX_BLOCK_SIZE];

        while (count) {
            const uint64_t lba =
                offset / size;

            const size_t within =
                size_t(offset % size);

            size_t amount;

            if (!within && count >= size) {

                // Read complete blocks directly into
                // the caller's buffer.

                const size_t blocks = count / size;

                amount = blocks * size;

                const auto result = read_blocks(
                    device,
                    lba,
                    blocks,
                    out
                );

                if (result != Result::Ok) {
                    return result;
                }

            } else {

                // Read one complete block.
                // Copy only the requested portion.

                const auto result = read_blocks(
                    device,
                    lba,
                    1,
                    scratch
                );

                if (result != Result::Ok) {
                    return result;
                }

                amount = size - within;

                if (amount > count) {
                    amount = count;
                }

                memcpy(
                    out,
                    scratch + within,
                    amount
                );
            }

            out += amount;
            offset += amount;
            count -= amount;
        }

        return Result::Ok;
    }

}