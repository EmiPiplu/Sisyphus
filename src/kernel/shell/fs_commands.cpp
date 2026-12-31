#include "fs_commands.hpp"

#include <fs/vfs.hpp>
#include <lib/memory.hpp>
#include <lib/string.hpp>
#include <lib/printf.hpp>

namespace kernel::shell {

    namespace {

        char cwd[vfs::PATH_CAPACITY] = "/";

        bool resolve(
            const char* path,
            vfs::Resolved& out
        ) {
            const auto result = vfs::resolve(
                path,
                cwd,
                out
            );

            if (result != vfs::Result::Ok) {
                printf(
                    "%s: %s\n",
                    path,
                    vfs::describe(result)
                );

                return false;
            }

            return true;
        }

        bool print_entry(
            const vfs::DirectoryEntry& entry,
            void*
        ) {
            if (entry.info.type == vfs::Type::Directory) {
                printf(
                    "  %s/\n",
                    entry.name
                );

            } else if (!entry.info.size_known) {
                printf(
                    "  %s (generated)\n",
                    entry.name
                );

            } else {
                printf(
                    "  %s (%llu bytes)\n",
                    entry.name,
                    static_cast<unsigned long long>(
                        entry.info.size
                    )
                );
            }

            return true;
        }

    }

    void command_pwd(const char* args) {
        if (*args) {
            printf("Usage: pwd\n");
            return;
        }

        printf("%s\n", cwd);
    }

    void command_cd(const char* args) {
        vfs::Resolved target{};

        if (!resolve(
                *args ? args : "/",
                target
            )) {
            return;
        }

        if (target.node.info.type
            != vfs::Type::Directory) {
            printf(
                "%s: not a directory\n",
                target.path
            );

            return;
        }

        memcpy(
            cwd,
            target.path,
            strlen(target.path) + 1
        );
    }

    void command_ls(const char* args) {
        vfs::Resolved target{};

        if (!resolve(
                *args ? args : ".",
                target
            )) {
            return;
        }

        if (target.node.info.type
            == vfs::Type::File) {
            print_entry(
                {target.path, target.node.info},
                nullptr
            );

            return;
        }

        const auto result = vfs::list(
            target.node,
            print_entry,
            nullptr
        );

        if (result != vfs::Result::Ok) {
            printf(
                "%s: %s\n",
                target.path,
                vfs::describe(result)
            );
        }
    }

    void command_cat(const char* args) {
        if (!*args) {
            printf("Usage: cat <path>\n");
            return;
        }

        vfs::Resolved target{};

        if (!resolve(args, target)) {
            return;
        }

        if (target.node.info.type
            != vfs::Type::File) {
            printf(
                "%s: is a directory\n",
                target.path
            );

            return;
        }

        constexpr size_t CHUNK = 1024;
        constexpr uint64_t MAX_PREVIEW = 4096;

        const bool known =
            target.node.info.size_known;

        const uint64_t size =
            target.node.info.size;

        const uint64_t limit =
            known
                ? (size < MAX_PREVIEW
                    ? size
                    : MAX_PREVIEW)
                : CHUNK;

        uint64_t offset = 0;

        char last = '\n';

        while (offset < limit) {
            char buffer[CHUNK + 1]{};

            const size_t request =
                limit - offset < CHUNK
                    ? size_t(limit - offset)
                    : CHUNK;

            size_t received = 0;

            const auto result = vfs::read(
                target.node,
                offset,
                buffer,
                request,
                received
            );

            if (result != vfs::Result::Ok
                || (known && !received)) {

                if (last != '\n') {
                    printf("\n");
                }

                printf(
                    "%s: read failed\n",
                    target.path
                );

                return;
            }

            size_t output = 0;

            for (size_t i = 0; i < received; ++i) {
                const auto c = uint8_t(buffer[i]);

                if (c == '\r') {
                    continue;
                }

                buffer[output++] =
                    (c == '\n'
                     || c == '\t'
                     || (c >= 32 && c < 127))
                        ? char(c)
                        : '?';
            }

            buffer[output] = '\0';

            if (output) {
                last = buffer[output - 1];

                printf("%s", buffer);
            }

            offset += received;

            // One snapshot for a generated file.
            if (!known) {
                break;
            }
        }

        if (last != '\n') {
            printf("\n");
        }

        if (known && offset < size) {
            printf(
                "[preview: %llu/%llu bytes]\n",
                static_cast<unsigned long long>(offset),
                static_cast<unsigned long long>(size)
            );

        } else if (!known && offset == CHUNK) {
            printf(
                "[single-read preview limit reached]\n"
            );
        }
    }

}