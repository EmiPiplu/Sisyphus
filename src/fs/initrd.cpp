#include "initrd.hpp"
#include <lib/memory.hpp>

namespace initrd {

    static constexpr size_t HEADER_SIZE = 110;

    static constexpr uint32_t TYPE_MASK = 0170000;
    static constexpr uint32_t REGULAR   = 0100000;
    static constexpr uint32_t DIRECTORY = 0040000;

    static const uint8_t* archive = nullptr;
    static size_t archive_size = 0;

    struct Entry {
        const char* name;
        size_t name_length;

        const uint8_t* data;
        size_t size;

        uint32_t mode;
        uint32_t links;
    };

    static bool parse_hex(
        const uint8_t* bytes,
        uint32_t& out
    ) {
        uint32_t value = 0;

        for (size_t i = 0; i < 8; ++i) {
            const uint8_t c = bytes[i];

            uint32_t digit;

            if (c >= '0' && c <= '9') {
                digit = c - '0';
            } else if (c >= 'a' && c <= 'f') {
                digit = c - 'a' + 10;
            } else if (c >= 'A' && c <= 'F') {
                digit = c - 'A' + 10;
            } else {
                return false;
            }

            value = (value << 4) | digit;
        }

        out = value;

        return true;
    }

    static bool align4(
        size_t& offset,
        size_t limit
    ) {
        const size_t padding =
            (4 - (offset & 3)) & 3;

        if (offset > limit ||
            padding > limit - offset) {
            return false;
        }

        offset += padding;

        return true;
    }

    static bool read_entry(
        const uint8_t* bytes,
        size_t limit,
        size_t& offset,
        Entry& out
    ) {
        if (offset > limit ||
            limit - offset < HEADER_SIZE) {
            return false;
        }

        const auto* header = bytes + offset;

        if (memcmp(header, "070701", 6) != 0) {
            return false;
        }

        uint32_t fields[13];

        for (size_t i = 0; i < 13; ++i) {
            if (!parse_hex(
                    header + 6 + i * 8,
                    fields[i]
                )) {
                return false;
            }
        }
        const size_t name_size = fields[11];
        const size_t file_size = fields[6];

        if (!name_size || fields[12] != 0) {
            return false;
        }

        size_t cursor = offset + HEADER_SIZE;

        if (name_size > limit - cursor) {
            return false;
        }

        const auto* name =
            reinterpret_cast<const char*>(
                bytes + cursor
            );

        if (name_size < 2 ||
            name[name_size - 1] != '\0') {
            return false;
        }

        for (size_t i = 0; i < name_size - 1; ++i) {
            if (name[i] == '\0') {
                return false;
            }
        }

        cursor += name_size;

        if (!align4(cursor, limit) ||
            file_size > limit - cursor) {
            return false;
        }

        const auto* data = bytes + cursor;

        cursor += file_size;

        if (!align4(cursor, limit)) {
            return false;
        }

        out = {
            name,
            name_size - 1,
            data,
            file_size,
            fields[1],
            fields[4]
        };

        offset = cursor;

        return true;
    }

    static bool name_is(
        const Entry& entry,
        const char* path
    ) {
        for (size_t i = 0;
            i < entry.name_length;
            ++i) {

            if (!path[i] ||
                path[i] != entry.name[i]) {
                return false;
            }
        }

        return path[entry.name_length] == '\0';
    }

    static bool is_trailer(const Entry& entry) {
        return name_is(entry, "TRAILER!!!");
    }

    bool mount(const void* data, size_t size) {
        if (archive || !data) {
            return false;
        }

        const auto* bytes =
            static_cast<const uint8_t*>(data);

        size_t offset = 0;

        while (offset < size) {
            Entry entry {};

            if (!read_entry(
                    bytes,
                    size,
                    offset,
                    entry
                )) {
                return false;
            }

            if (is_trailer(entry)) {
                if (entry.size != 0) {
                    return false;
                }

                for (size_t i = offset; i < size; ++i) {
                    if (bytes[i] != 0) {
                        return false;
                    }
                }

                archive = bytes;
                archive_size = size;

                return true;
            }

            const uint32_t type =
                entry.mode & TYPE_MASK;

            if (type == REGULAR) {
                if (entry.links != 1) {
                    return false;
                }
            } else if (type == DIRECTORY) {
                if (entry.size != 0) {
                    return false;
                }
            } else {
                return false;
            }
        }

        return false;
    }

    bool visit(Visitor visitor, void* context) {
        if (!archive || !visitor) {
            return false;
        }

        size_t offset = 0;

        while (offset < archive_size) {
            Entry entry{};

            if (!read_entry(
                    archive,
                    archive_size,
                    offset,
                    entry
                )) {
                return false;
            }

            if (is_trailer(entry)) {
                return true;
            }

            const EntryView view{
                entry.name,
                {entry.data, entry.size},
                (entry.mode & TYPE_MASK) == DIRECTORY
            };

            if (!visitor(view, context)) {
                return false;
            }
        }

        return false;
    }

    bool available() {
        return archive != nullptr;
    }
    
    bool find(const char* path, File& out) {
        if (!archive || !path || !*path) {
            return false;
        }

        if (path[0] == '.' && path[1] == '/') {
            path += 2;
        }

        if (!*path) {
            return false;
        }

        size_t offset = 0;

        File result {};
        bool found = false;

        while (offset < archive_size) {
            Entry entry {};

            if (!read_entry(
                    archive,
                    archive_size,
                    offset,
                    entry
                )) {
                return false;
            }

            if (is_trailer(entry)) {
                if (found) {
                    out = result;
                }

                return found;
            }

            if ((entry.mode & TYPE_MASK) != REGULAR) {
                continue;
            }
            if (entry.name_length >= 2 &&
                entry.name[0] == '.' &&
                entry.name[1] == '/') {

                entry.name += 2;
                entry.name_length -= 2;
            }

            if (name_is(entry, path)) {
                if (found) {
                    return false;
                }

                result = {
                    entry.data,
                    entry.size
                };

                found = true;
            }
        }

        return false;
    }

}