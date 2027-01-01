#include "vfs.hpp"

#include <lib/memory.hpp>
#include <lib/string.hpp>

namespace vfs {

    namespace {

        constexpr size_t MAX_MOUNTS = 16;
        constexpr size_t MAX_DEPTH = 64;

        struct Mount {
            char name[NAME_CAPACITY]{};
            const Filesystem* filesystem = nullptr;
        };

        constinit Mount mounts[MAX_MOUNTS]{};
        constinit size_t mount_count = 0;

        Node root() {
            return {
                nullptr,
                {0, Type::Directory, 0}
            };
        }

        bool valid_name(const char* name) {
            if (!name || !*name) {
                return false;
            }

            for (size_t n = 0; name[n]; ++n) {
                if (n >= NAME_CAPACITY - 1
                    || name[n] == '/'
                    || uint8_t(name[n]) < 32
                    || uint8_t(name[n]) == 127) {
                    return false;
                }
            }

            return strcmp(name, ".") != 0
                && strcmp(name, "..") != 0;
        }

        Result lookup(
            const Node& parent,
            const char* name,
            Node& out
        ) {
            if (parent.info.type != Type::Directory) {
                return Result::NotDirectory;
            }

            if (!parent.filesystem) {
                for (size_t i = 0; i < mount_count; ++i) {
                    if (strcmp(mounts[i].name, name) == 0) {
                        const auto* fs = mounts[i].filesystem;

                        out = {
                            fs,
                            fs->root
                        };

                        return Result::Ok;
                    }
                }

                return Result::NotFound;
            }

            const auto* fs = parent.filesystem;
            NodeInfo info{};

            const auto result = fs->operations->lookup(
                fs->context,
                parent.info.id,
                name,
                info
            );

            if (result == Result::Ok) {
                out = {
                    fs,
                    info
                };
            }

            return result;
        }

        struct Cursor {
            Resolved current{};
            Node parents[MAX_DEPTH]{};
            size_t depth = 0;
            size_t length = 1;
        };

        Result walk(Cursor& cursor, const char* path) {
            while (*path) {
                if (cursor.current.node.info.type
                    != Type::Directory) {
                    return Result::NotDirectory;
                }

                if (*path == '/') {
                    ++path;
                    continue;
                }

                char name[NAME_CAPACITY]{};
                size_t n = 0;

                while (*path && *path != '/') {
                    if (n == NAME_CAPACITY - 1) {
                        return Result::TooLong;
                    }

                    name[n++] = *path++;
                }

                if (strcmp(name, ".") == 0) {
                    continue;
                }

                if (strcmp(name, "..") == 0) {
                    if (cursor.depth) {
                        cursor.current.node =
                            cursor.parents[--cursor.depth];

                        while (
                            cursor.length > 1 &&
                            cursor.current.path[
                                cursor.length - 1
                            ] != '/'
                        ) {
                            --cursor.length;
                        }

                        if (cursor.length > 1) {
                            --cursor.length;
                        }

                        cursor.current.path[cursor.length] =
                            '\0';
                    }

                    continue;
                }

                if (!valid_name(name)) {
                    return Result::InvalidPath;
                }

                const size_t separator =
                    cursor.length == 1 ? 0 : 1;

                if (cursor.depth == MAX_DEPTH
                    || n + separator >=
                       PATH_CAPACITY - cursor.length) {
                    return Result::TooLong;
                }

                Node next{};

                const auto result = lookup(
                    cursor.current.node,
                    name,
                    next
                );

                if (result != Result::Ok) {
                    return result;
                }

                cursor.parents[cursor.depth++] =
                    cursor.current.node;

                cursor.current.node = next;

                if (separator) {
                    cursor.current.path[cursor.length++] =
                        '/';
                }

                memcpy(
                    cursor.current.path + cursor.length,
                    name,
                    n + 1
                );

                cursor.length += n;
            }

            return Result::Ok;
        }

    }

    bool mount_root_child(
        const char* name,
        const Filesystem& fs
    ) {
        if (!valid_name(name)
            || mount_count == MAX_MOUNTS
            || fs.root.type != Type::Directory
            || !fs.operations
            || !fs.operations->lookup
            || !fs.operations->read
            || !fs.operations->list) {
            return false;
        }

        for (size_t i = 0; i < mount_count; ++i) {
            if (strcmp(mounts[i].name, name) == 0) {
                return false;
            }
        }

        auto& mount = mounts[mount_count++];

        memcpy(
            mount.name,
            name,
            strlen(name) + 1
        );

        mount.filesystem = &fs;

        return true;
    }

    Result resolve(
        const char* path,
        const char* cwd,
        Resolved& out
    ) {
        if (!path || !*path) {
            return Result::InvalidPath;
        }

        Cursor cursor{};

        cursor.current.node = root();
        cursor.current.path[0] = '/';

        if (*path != '/') {
            if (!cwd || *cwd != '/') {
                return Result::InvalidPath;
            }

            const auto result = walk(cursor, cwd);

            if (result != Result::Ok) {
                return result;
            }

            if (cursor.current.node.info.type
                != Type::Directory) {
                return Result::NotDirectory;
            }
        }

        const auto result = walk(cursor, path);

        if (result == Result::Ok) {
            out = cursor.current;
        }

        return result;
    }

    Result read(
        const Node& node,
        uint64_t offset,
        void* buffer,
        size_t count,
        size_t& transferred
    ) {
        transferred = 0;

        if (node.info.type == Type::Directory) {
            return Result::IsDirectory;
        }

        if ((node.info.type != Type::File
             && node.info.type != Type::CharacterDevice
             && node.info.type != Type::BlockDevice)
            || !node.filesystem || (!buffer && count)) {
            return Result::IoError;
        }

        if (!count) {
            return Result::Ok;
        }

        if (node.info.size_known) {
            if (offset >= node.info.size) {
                return Result::Ok;
            }

            const uint64_t remaining =
                node.info.size - offset;

            if (remaining < count) {
                count = size_t(remaining);
            }
        }

        const auto* fs = node.filesystem;

        const auto result = fs->operations->read(
            fs->context,
            node.info.id,
            offset,
            buffer,
            count,
            transferred
        );

        if (transferred > count) {
            transferred = 0;
            return Result::IoError;
        }

        return result;
    }

	Result write(
        const Node& node,
        uint64_t offset,
        const void* buffer,
        size_t count,
        size_t& transferred
    ) {
        transferred = 0;

        if (node.info.type == Type::Directory) {
            return Result::IsDirectory;
        }

        if ((node.info.type != Type::File
             && node.info.type != Type::CharacterDevice
             && node.info.type != Type::BlockDevice)
            || !node.filesystem || (!buffer && count)) {
            return Result::IoError;
        }

        const auto* fs = node.filesystem;

        if (!fs->operations->write) {
            return Result::ReadOnly;
        }

        const auto result = fs->operations->write(
            fs->context,
            node.info.id,
            offset,
            buffer,
            count,
            transferred
        );

        if (transferred > count) {
            transferred = 0;
            return Result::IoError;
        }

        return result;
    }

    Result list(
        const Node& node,
        Visitor visitor,
        void* context
    ) {
        if (!visitor) {
            return Result::IoError;
        }

        if (node.info.type != Type::Directory) {
            return Result::NotDirectory;
        }

        if (!node.filesystem) {
            for (size_t i = 0; i < mount_count; ++i) {
                const DirectoryEntry entry{
                    mounts[i].name,
                    mounts[i].filesystem->root
                };

                if (!visitor(entry, context)) {
                    break;
                }
            }

            return Result::Ok;
        }

        const auto* fs = node.filesystem;

        return fs->operations->list(
            fs->context,
            node.info.id,
            visitor,
            context
        );
    }

    const char* describe(Result result) {
        switch (result) {
            case Result::Ok:
                return "OK";

            case Result::NotFound:
                return "not found";

            case Result::NotDirectory:
                return "not a directory";

            case Result::IsDirectory:
                return "is a directory";

            case Result::InvalidPath:
                return "invalid path";

            case Result::TooLong:
                return "path or component too long";

            case Result::IoError:
                return "filesystem error";

            case Result::ReadOnly:
                return "read-only file or filesystem";

            case Result::Unsupported:
                return "operation not supported";
        }

        return "unknown error";
    }

}