#include "virtual_fs.hpp"

#include <lib/memory.hpp>
#include <lib/string.hpp>

namespace vfs::virtualfs {

    bool Tree::add(
        Id parent,
        const char* name,
        Type type,
        Generator generate,
        const void* context,
        Id& out
    ) {
        if (published_
            || used_ == MAX_NODES
            || parent >= used_
            || items_[parent].type != Type::Directory
            || !name
            || !*name) {
            return false;
        }

        size_t n = 0;

        for (; name[n]; ++n) {
            const auto c = uint8_t(name[n]);

            if (n == NAME_CAPACITY - 1
                || c == '/'
                || c < 32
                || c == 127) {
                return false;
            }
        }

        if (strcmp(name, ".") == 0
            || strcmp(name, "..") == 0) {
            return false;
        }

        for (size_t i = 1; i < used_; ++i) {
            if (items_[i].parent == parent
                && strcmp(items_[i].name, name) == 0) {
                return false;
            }
        }

        const Id id = used_++;

        auto& item = items_[id];

        memcpy(item.name, name, n + 1);

        item.parent = parent;
        item.type = type;
        item.generate = generate;
        item.context = context;

        out = id;

        return true;
    }

    bool Tree::directory(
        Id parent,
        const char* name,
        Id& out
    ) {
        return add(
            parent,
            name,
            Type::Directory,
            nullptr,
            nullptr,
            out
        );
    }

    bool Tree::file(
        Id parent,
        const char* name,
        Generator generate,
        const void* context
    ) {
        Id id{};

        return generate && add(
            parent,
            name,
            Type::File,
            generate,
            context,
            id
        );
    }

	bool Tree::device(
        Id parent,
        const char* name,
        const DeviceOperations& ops,
        const void* context
    ) {
        if (!ops.read && !ops.write) {
            return false;
        }

        Id id{};

        if (!add(
                parent,
                name,
                Type::CharacterDevice,
                nullptr,
                context,
                id
            )) {
            return false;
        }

        items_[id].device = ops;

        return true;
    }

    bool Tree::block_device(
        Id parent,
        const char* name,
        uint64_t size,
        const DeviceOperations& ops,
        const void* context
    ) {
        if (!size || !ops.read || ops.write) {
            return false;
        }

        Id id{};

        if (!add(
                parent,
                name,
                Type::BlockDevice,
                nullptr,
                context,
                id
            )) {

            return false;
        }

        items_[id].device = ops;
        items_[id].size = size;

        return true;
    }

    NodeInfo Tree::info(Id id) const {
        const auto& item = items_[id];

        return {
            id,
            item.type,
            item.size,

            item.type == Type::Directory ||
            item.type == Type::BlockDevice
        };
    }

    Result Tree::lookup(
        const void* context,
        Id directory,
        const char* name,
        NodeInfo& out
    ) {
        const auto& tree =
            *static_cast<const Tree*>(context);

        if (directory >= tree.used_) {
            return Result::IoError;
        }

        if (tree.items_[directory].type
            != Type::Directory) {
            return Result::NotDirectory;
        }

        for (size_t i = 1; i < tree.used_; ++i) {
            if (tree.items_[i].parent == directory
                && strcmp(tree.items_[i].name, name) == 0) {

                out = tree.info(i);

                return Result::Ok;
            }
        }

        return Result::NotFound;
    }

    Result Tree::read(
        const void* context,
        Id file,
        uint64_t offset,
        void* buffer,
        size_t count,
        size_t& transferred
    ) {
        transferred = 0;

        const auto& tree =
            *static_cast<const Tree*>(context);

        if (file >= tree.used_) {
            return Result::IoError;
        }

        const auto& item = tree.items_[file];

        if (item.type == Type::Directory) {
            return Result::IsDirectory;
        }

        if (!count) {
            return Result::Ok;
        }

        if (!buffer) {
            return Result::IoError;
        }

        // Character device.
        if (item.type == Type::CharacterDevice ||
            item.type == Type::BlockDevice) {
            if (!item.device.read) {
                return Result::Unsupported;
            }

            return item.device.read(
                item.context,
                offset,
                buffer,
                count,
                transferred
            );
        }

        // Generated regular file.
        if (item.type != Type::File
            || !item.generate) {
            return Result::IoError;
        }

        if (offset >= SNAPSHOT_CAPACITY) {
            return Result::Ok;
        }

        char snapshot[SNAPSHOT_CAPACITY]{};

        size_t length = 0;

        const auto result = item.generate(
            item.context,
            snapshot,
            sizeof(snapshot),
            length
        );

        if (result != Result::Ok) {
            return result;
        }

        if (length > sizeof(snapshot)) {
            return Result::IoError;
        }

        if (offset >= length) {
            return Result::Ok;
        }

        const size_t remaining =
            length - size_t(offset);

        if (count > remaining) {
            count = remaining;
        }

        memcpy(
            buffer,
            snapshot + size_t(offset),
            count
        );

        transferred = count;

        return Result::Ok;
    }

	Result Tree::write(
        const void* context,
        Id file,
        uint64_t offset,
        const void* buffer,
        size_t count,
        size_t& transferred
    ) {
        transferred = 0;

        const auto& tree =
            *static_cast<const Tree*>(context);

        if (file >= tree.used_) {
            return Result::IoError;
        }

        const auto& item = tree.items_[file];

        if (item.type == Type::Directory) {
            return Result::IsDirectory;
        }

        if (item.type == Type::File ||
            item.type == Type::BlockDevice) {

            return Result::ReadOnly;
        }

        if (item.type != Type::CharacterDevice) {
            return Result::IoError;
        }

        if (!item.device.write) {
            return Result::Unsupported;
        }

        if (!count) {
            return Result::Ok;
        }

        if (!buffer) {
            return Result::IoError;
        }

        return item.device.write(
            item.context,
            offset,
            buffer,
            count,
            transferred
        );
    }

    Result Tree::list(
        const void* context,
        Id directory,
        Visitor visitor,
        void* visitor_context
    ) {
        const auto& tree =
            *static_cast<const Tree*>(context);

        if (directory >= tree.used_) {
            return Result::IoError;
        }

        if (tree.items_[directory].type
            != Type::Directory) {
            return Result::NotDirectory;
        }

        for (size_t i = 1; i < tree.used_; ++i) {
            if (tree.items_[i].parent != directory) {
                continue;
            }

            const DirectoryEntry entry{
                tree.items_[i].name,
                tree.info(i)
            };

            if (!visitor(entry, visitor_context)) {
                break;
            }
        }

        return Result::Ok;
    }

    bool Tree::mount(const char* name) {
        if (published_) {
            return false;
        }

        static constexpr Operations ops{
            lookup,
            read,
            list,
            write
        };

        filesystem_ = {
            &ops,
            this,
            info(ROOT)
        };

        if (!mount_root_child(name, filesystem_)) {
            return false;
        }

        published_ = true;

        return true;
    }

}