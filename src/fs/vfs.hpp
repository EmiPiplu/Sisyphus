#pragma once

#include <stddef.h>
#include <stdint.h>

namespace vfs {

    inline constexpr size_t NAME_CAPACITY = 128;
    inline constexpr size_t PATH_CAPACITY = 512;

    enum class Type : uint8_t {
        Invalid,
        File,
        Directory,
        CharacterDevice,
        BlockDevice
    };

    enum class Result : uint8_t {
        Ok,
        NotFound,
        NotDirectory,
        IsDirectory,
        InvalidPath,
        TooLong,
        IoError,
        ReadOnly,
        Unsupported
    };

    struct NodeInfo {
        uint64_t id = 0;
        Type type = Type::Invalid;
        uint64_t size = 0;
        bool size_known = true;
    };

    struct DirectoryEntry {
        const char* name;
        NodeInfo info;
    };

    // Returning false ends directory iteration successfully.
    using Visitor = bool (*)(const DirectoryEntry&, void*);

    struct Operations {
        Result (*lookup)(
            const void* context,
            uint64_t directory,
            const char* name,
            NodeInfo& out
        );

        Result (*read)(
            const void* context,
            uint64_t file,
            uint64_t offset,
            void* buffer,
            size_t count,
            size_t& transferred
        );

        Result (*list)(
            const void* context,
            uint64_t directory,
            Visitor visitor,
            void* visitor_context
        );

        Result (*write)(
            const void* context,
            uint64_t file,
            uint64_t offset,
            const void* buffer,
            size_t count,
            size_t& transferred
        ) = nullptr;
    };

    struct Filesystem {
        const Operations* operations;
        const void* context;
        NodeInfo root;
    };

    struct Node {
        const Filesystem* filesystem = nullptr;
        NodeInfo info{};
    };

    struct Resolved {
        Node node{};
        char path[PATH_CAPACITY]{};
    };

    // Boot-time only. Filesystem and context must remain alive.
    // This version supports mounts immediately beneath /.
    bool mount_root_child(
        const char* name,
        const Filesystem& fs
    );

    Result resolve(
        const char* path,
        const char* cwd,
        Resolved& out
    );

    Result read(
        const Node& node,
        uint64_t offset,
        void* buffer,
        size_t count,
        size_t& transferred
    );

	Result write(
        const Node& node,
        uint64_t offset,
        const void* buffer,
        size_t count,
        size_t& transferred
    );

    Result list(
        const Node& node,
        Visitor visitor,
        void* context
    );

    const char* describe(Result result);

}