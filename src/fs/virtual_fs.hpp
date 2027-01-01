#pragma once

#include "vfs.hpp"

namespace vfs::virtualfs {

    using Id = uint64_t;

    inline constexpr Id ROOT = 0;
    inline constexpr size_t MAX_NODES = 128;
    inline constexpr size_t SNAPSHOT_CAPACITY = 512;

    using Generator = Result (*)(
        const void* context,
        char* buffer,
        size_t capacity,
        size_t& length
    );

    struct DeviceOperations {

        Result (*read)(
            const void* context,
            uint64_t offset,
            void* buffer,
            size_t count,
            size_t& transferred
        ) = nullptr;

        Result (*write)(
            const void* context,
            uint64_t offset,
            const void* buffer,
            size_t count,
            size_t& transferred
        ) = nullptr;

    };

    class Tree {
    public:

        constexpr Tree() = default;

        Tree(const Tree&) = delete;
        Tree& operator=(const Tree&) = delete;

        bool directory(
            Id parent,
            const char* name,
            Id& out
        );

        bool file(
            Id parent,
            const char* name,
            Generator generate,
            const void* context = nullptr
        );

        bool device(
            Id parent,
            const char* name,
            const DeviceOperations& ops,
            const void* context = nullptr
        );

		bool block_device(
            Id parent,
            const char* name,
            uint64_t size,
            const DeviceOperations& ops,
            const void* context
        );

        bool mount(const char* name);

    private:

        struct Item {
            char name[NAME_CAPACITY]{};

            Id parent = ROOT;

            Type type = Type::Directory;

			uint64_t size = 0;

            Generator generate = nullptr;

            DeviceOperations device{};

            const void* context = nullptr;
        };

        Item items_[MAX_NODES]{};

        size_t used_ = 1;

        bool published_ = false;

        Filesystem filesystem_{};

        bool add(
            Id parent,
            const char* name,
            Type type,
            Generator generate,
            const void* context,
            Id& out
        );

        NodeInfo info(Id id) const;

        static Result lookup(
            const void* context,
            Id directory,
            const char* name,
            NodeInfo& out
        );

        static Result read(
            const void* context,
            Id file,
            uint64_t offset,
            void* buffer,
            size_t count,
            size_t& transferred
        );

        static Result write(
            const void* context,
            Id file,
            uint64_t offset,
            const void* buffer,
            size_t count,
            size_t& transferred
        );

        static Result list(
            const void* context,
            Id directory,
            Visitor visitor,
            void* visitor_context
        );
    };

}