#include "initrd_fs.hpp"
#include "initrd.hpp"
#include "vfs.hpp"

#include <lib/memory.hpp>
#include <lib/string.hpp>

namespace vfs {

    namespace {

        constexpr size_t MAX_NODES = 1024;

        struct Item {
            char name[NAME_CAPACITY]{};
            size_t parent = 0;
            Type type = Type::Directory;
            bool declared = false;
            ::initrd::File file{};
        };

        constinit Item items[MAX_NODES]{};
        constinit size_t used = 0;
        constinit bool mounted = false;

        size_t find_child(
            size_t parent,
            const char* name
        ) {
            for (size_t i = 1; i < used; ++i) {
                if (items[i].parent == parent
                    && strcmp(items[i].name, name) == 0) {
                    return i;
                }
            }

            return MAX_NODES;
        }

        size_t add_child(
            size_t parent,
            const char* name
        ) {
            if (used == MAX_NODES) {
                return MAX_NODES;
            }

            const size_t i = used++;
            auto& item = items[i];

            item = {};
            item.parent = parent;

            memcpy(
                item.name,
                name,
                strlen(name) + 1
            );

            return i;
        }

        bool insert(
            const ::initrd::EntryView& entry,
            void*
        ) {
            const char* path = entry.path;

            if (*path == '/') {
                return false;
            }

            // CPIO archives commonly begin names with "./".
            while (path[0] == '.' && path[1] == '/') {
                path += 2;
            }

            if (!*path || strcmp(path, ".") == 0) {
                if (!entry.directory
                    || items[0].declared) {
                    return false;
                }

                items[0].declared = true;
                return true;
            }

            size_t parent = 0;

            for (;;) {
                char name[NAME_CAPACITY]{};
                size_t n = 0;

                while (*path && *path != '/') {
                    const auto c = uint8_t(*path);

                    if (n == NAME_CAPACITY - 1
                        || c < 32
                        || c == 127) {
                        return false;
                    }

                    name[n++] = *path++;
                }

                if (!n
                    || strcmp(name, ".") == 0
                    || strcmp(name, "..") == 0) {
                    return false;
                }

                if (*path == '/') {
                    ++path;

                    if (!*path && !entry.directory) {
                        return false;
                    }
                }

                const bool last = !*path;

                size_t i = find_child(parent, name);

                if (i == MAX_NODES) {
                    i = add_child(parent, name);

                    if (i == MAX_NODES) {
                        return false;
                    }
                }

                auto& item = items[i];

                if (item.type != Type::Directory) {
                    return false;
                }

                if (last) {
                    // An implicit directory can later
                    // be declared, but not replaced by
                    // a regular file if it has children.

                    if (item.declared) {
                        return false;
                    }

                    if (!entry.directory) {
                        for (
                            size_t child = 1;
                            child < used;
                            ++child
                        ) {
                            if (items[child].parent == i) {
                                return false;
                            }
                        }
                    }

                    item.type =
                        entry.directory
                            ? Type::Directory
                            : Type::File;

                    item.file = entry.file;
                    item.declared = true;

                    return true;
                }

                parent = i;
            }
        }

        NodeInfo info(size_t i) {
            return {
                i,
                items[i].type,
                items[i].type == Type::File
                    ? items[i].file.size
                    : 0
            };
        }

        Result lookup(
            const void*,
            uint64_t directory,
            const char* name,
            NodeInfo& out
        ) {
            if (directory >= used) {
                return Result::IoError;
            }

            if (items[directory].type
                != Type::Directory) {
                return Result::NotDirectory;
            }

            const size_t i = find_child(
                size_t(directory),
                name
            );

            if (i == MAX_NODES) {
                return Result::NotFound;
            }

            out = info(i);

            return Result::Ok;
        }

        Result read(
            const void*,
            uint64_t file,
            uint64_t offset,
            void* buffer,
            size_t count,
            size_t& transferred
        ) {
            transferred = 0;

            if (file >= used) {
                return Result::IoError;
            }

            if (items[file].type != Type::File) {
                return Result::IsDirectory;
            }

            const auto& data = items[file].file;

            if (offset >= data.size || !count) {
                return Result::Ok;
            }

            if (!buffer) {
                return Result::IoError;
            }

            const size_t remaining =
                data.size - size_t(offset);

            if (count > remaining) {
                count = remaining;
            }

            memcpy(
                buffer,
                data.data + size_t(offset),
                count
            );

            transferred = count;

            return Result::Ok;
        }

        Result list(
            const void*,
            uint64_t directory,
            Visitor visitor,
            void* context
        ) {
            if (directory >= used) {
                return Result::IoError;
            }

            if (items[directory].type
                != Type::Directory) {
                return Result::NotDirectory;
            }

            for (size_t i = 1; i < used; ++i) {
                if (items[i].parent != directory) {
                    continue;
                }

                const DirectoryEntry entry{
                    items[i].name,
                    info(i)
                };

                if (!visitor(entry, context)) {
                    break;
                }
            }

            return Result::Ok;
        }

        constexpr Operations ops{
            lookup,
            read,
            list
        };

        constexpr Filesystem filesystem{
            &ops,
            nullptr,
            {0, Type::Directory, 0}
        };

    }

    bool mount_initrd() {
        if (mounted || !::initrd::available()) {
            return false;
        }

        used = 1;
        items[0] = {};

        if (!::initrd::visit(insert, nullptr)
            || !mount_root_child("initrd", filesystem)) {
            used = 0;
            return false;
        }

        mounted = true;

        return true;
    }

}