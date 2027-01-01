#include "devfs.hpp"
#include "virtual_fs.hpp"

#include <lib/memory.hpp>
#include <lib/printf.hpp>
#include <storage/block.hpp>

#include <kernel/sync/output_guard.hpp>

namespace vfs::devfs {

    namespace {

        namespace vf = virtualfs;

        constinit vf::Tree tree;

        // ----------------------------------------
        // /dev/null
        // ----------------------------------------

        Result null_read(
            const void*,
            uint64_t,
            void*,
            size_t,
            size_t& transferred
        ) {
            transferred = 0;

            return Result::Ok;
        }

        Result discard_write(
            const void*,
            uint64_t,
            const void*,
            size_t count,
            size_t& transferred
        ) {
            transferred = count;

            return Result::Ok;
        }

        // ----------------------------------------
        // /dev/zero
        // ----------------------------------------

        Result zero_read(
            const void*,
            uint64_t,
            void* buffer,
            size_t count,
            size_t& transferred
        ) {
            memset(
                buffer,
                0,
                count
            );

            transferred = count;

            return Result::Ok;
        }

        // ----------------------------------------
        // /dev/console
        // ----------------------------------------

        Result console_write(
            const void*,
            uint64_t,
            const void* buffer,
            size_t count,
            size_t& transferred
        ) {
            constexpr size_t MAX_CHUNK = 64;

            const size_t amount =
                count < MAX_CHUNK
                    ? count
                    : MAX_CHUNK;

            const auto* bytes =
                static_cast<const char*>(buffer);

            {
                kernel::output::Guard guard;

                for (size_t i = 0; i < amount; ++i) {
                    kernel::output::put_unlocked(
                        bytes[i]
                    );
                }
            }

            transferred = amount;

            return Result::Ok;
        }

        // ----------------------------------------
        // Device operation tables
        // ----------------------------------------

		Result block_read(
            const void* context,
            uint64_t offset,
            void* buffer,
            size_t count,
            size_t& transferred
        ) {
            transferred = 0;

            const auto& device =
                *static_cast<
                    const storage::block::Device*
                >(context);

            if (storage::block::read_bytes(
                    device,
                    offset,
                    buffer,
                    count
                ) != storage::block::Result::Ok) {

                return Result::IoError;
            }

            transferred = count;

            return Result::Ok;
        }

        constexpr vf::DeviceOperations block_ops{
            block_read,
            nullptr
        };

        constexpr vf::DeviceOperations null_ops{
            null_read,
            discard_write
        };

        constexpr vf::DeviceOperations zero_ops{
            zero_read,
            discard_write
        };

        constexpr vf::DeviceOperations console_ops{
            nullptr,
            console_write
        };

    }

    bool mount() {
        if (!tree.device(
                vf::ROOT, "null", null_ops
            ) ||
            !tree.device(
                vf::ROOT, "zero", zero_ops
            ) ||
            !tree.device(
                vf::ROOT, "console", console_ops
            )) {

            return false;
        }

        namespace blk = storage::block;

        for (size_t i = 0; i < blk::count(); ++i) {
            const auto* device = blk::at(i);

            if (!device ||
                !tree.block_device(
                    vf::ROOT,
                    device->name,
                    blk::size_bytes(*device),
                    block_ops,
                    device
                )) {

                return false;
            }
        }

        return tree.mount("dev");
    }

}