#include "block_devices.hpp"

#include "controller.hpp"
#include "namespaces.hpp"
#include "io_queue.hpp"

#include <storage/block.hpp>
#include <kernel/log/log.hpp>

namespace drivers::nvme {

    namespace {

        namespace blk = storage::block;

        struct NamespaceBinding {
            uint32_t controller_index;
            uint32_t nsid;
            uint32_t block_size;
            uint64_t block_count;
        };

        constinit NamespaceBinding
            bindings[blk::MAX_DEVICES] {};

        constinit size_t used_bindings = 0;

        constinit bool registration_attempted = false;

        void append_decimal(
            char*& out,
            uint32_t value
        ) {
            char digits[10];

            unsigned length = 0;

            do {
                digits[length++] =
                    char('0' + value % 10u);

                value /= 10u;

            } while (value);

            while (length) {
                *out++ = digits[--length];
            }
        }

        void make_name(
            blk::Device& device,
            uint32_t controller_index,
            uint32_t nsid
        ) {
            static_assert(
                blk::NAME_CAPACITY >=
                    4 + 10 + 1 + 10 + 1
            );

            char* out = device.name;

            *out++ = 'n';
            *out++ = 'v';
            *out++ = 'm';
            *out++ = 'e';

            append_decimal(out, controller_index);

            *out++ = 'n';

            append_decimal(out, nsid);

            *out = '\0';
        }

        blk::Result namespace_read(
            void* context,
            uint64_t lba,
            uint32_t blocks,
            void* buffer
        ) {
            const auto* binding =
                static_cast<const NamespaceBinding*>(
                    context
                );

            if (!binding ||
                !buffer ||
                !blocks ||
                !binding->block_size ||
                blocks >
                    IO_READ_MAX_BYTES /
                        binding->block_size) {

                return blk::Result::InvalidArgument;
            }

            if (lba >= binding->block_count ||
                uint64_t(blocks) >
                    binding->block_count - lba) {

                return blk::Result::OutOfRange;
            }

            const size_t bytes =
                size_t(blocks) * binding->block_size;

            return drivers::nvme::read_blocks(
                binding->controller_index,
                binding->nsid,
                lba,
                blocks,
                buffer,
                bytes
            )
                ? blk::Result::Ok
                : blk::Result::IoError;
        }

    }

    void register_block_devices() {
        if (registration_attempted) {
            return;
        }

        registration_attempted = true;

        uint32_t eligible = 0;
        uint32_t registered = 0;

        for (uint32_t i = 0; i < count(); ++i) {

            const auto* queue =
                io_queue_at(i);

            const auto* inventory =
                namespace_inventory(i);

            if (!queue ||
                queue->state != IoQueueState::Ready ||
                !queue->read_buffer.allocated() ||
                !inventory) {

                continue;
            }

            for (uint32_t n = 0;
                 n < inventory->count;
                 ++n) {

                const auto& ns =
                    inventory->entries[n];

                if (!ns.identified ||
                    !ns.io_compatible ||
                    !ns.nsid ||
                    !ns.block_count ||
                    ns.block_size < 512 ||
                    ns.block_size > IO_READ_MAX_BYTES ||
                    ns.metadata_bytes ||
                    ns.protection_type ||
                    ns.extended_lba) {

                    continue;
                }

                ++eligible;

                if (used_bindings >= blk::MAX_DEVICES) {
                    continue;
                }

                NamespaceBinding& binding =
                    bindings[used_bindings];

                binding = {
                    i,
                    ns.nsid,
                    ns.block_size,
                    ns.block_count
                };

                blk::Device device {};

                make_name(device, i, ns.nsid);

                device.block_size = ns.block_size;

                device.max_blocks_per_read =
                    uint32_t(
                        IO_READ_MAX_BYTES /
                        ns.block_size
                    );

                device.block_count = ns.block_count;

                device.read = namespace_read;

                device.context = &binding;

                const auto* published =
                    blk::register_device(device);

                if (!published) {
                    continue;
                }

                ++used_bindings;
                ++registered;

                kernel::KLog(
                    kernel::LogLevel::Ok,
                    "NVMe %u NSID=%u: registered %s "
                    "(%llu bytes, read-only)",
                    i,
                    ns.nsid,
                    published->name,
                    static_cast<unsigned long long>(
                        blk::size_bytes(*published)
                    )
                );
            }
        }

        kernel::KLog(
            registered == eligible && registered != 0
                ? kernel::LogLevel::Ok
                : kernel::LogLevel::Warn,
            "NVMe block devices: %u/%u namespaces registered",
            registered,
            eligible
        );
    }

}