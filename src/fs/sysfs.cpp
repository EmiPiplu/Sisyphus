#include "sysfs.hpp"
#include "virtual_fs.hpp"

#include <lib/printf.hpp>

#include <kernel/time/clocksource.hpp>
#include <kernel/input/input.hpp>
#include <kernel/log/log.hpp>

#include <arch/x86_64/smp/smp.hpp>
#include <memory/physical.hpp>

namespace vfs::sysfs {

    namespace {

        namespace vf = virtualfs;
        namespace time = kernel::time;
        namespace smp = x86_64::smp;

        constinit vf::Tree tree;

        struct Sink {
            char* buffer;
            size_t capacity;
            size_t used = 0;
        };

        void put(char c, void* context) {
            auto& sink =
                *static_cast<Sink*>(context);

            if (sink.used < sink.capacity) {
                sink.buffer[sink.used++] = c;
            }
        }

        Result format(
            char* buffer,
            size_t capacity,
            size_t& length,
            const char* fmt,
            ...
        ) __attribute__((format(printf, 4, 5)));

        Result format(
            char* buffer,
            size_t capacity,
            size_t& length,
            const char* fmt,
            ...
        ) {
            length = 0;

            Sink sink{
                buffer,
                capacity
            };

            va_list args;

            va_start(args, fmt);

            const int n = kernel::vformat(
                put,
                &sink,
                fmt,
                args
            );

            va_end(args);

            if (n < 0 || size_t(n) > capacity) {
                return Result::IoError;
            }

            length = sink.used;

            return Result::Ok;
        }

        // ----------------------------------------
        // Kernel information
        // ----------------------------------------

        Result name(
            const void*,
            char* b,
            size_t cap,
            size_t& n
        ) {
            return format(
                b,
                cap,
                n,
                "Sisyphus\n"
            );
        }

        Result uptime(
            const void*,
            char* b,
            size_t cap,
            size_t& n
        ) {
            if (!time::available()) {
                return Result::IoError;
            }

            const uint64_t ns =
                time::monotonic_ns();

            if (!time::healthy()) {
                return Result::IoError;
            }

            return format(
                b,
                cap,
                n,
                "%llu.%03llu\n",
                static_cast<unsigned long long>(
                    ns / 1'000'000'000ull
                ),
                static_cast<unsigned long long>(
                    (ns / 1'000'000ull) % 1000
                )
            );
        }

        Result clocksource(
            const void*,
            char* b,
            size_t cap,
            size_t& n
        ) {
            if (!time::available()) {
                return Result::IoError;
            }

            const auto info =
                time::information();

            if (!info.name) {
                return Result::IoError;
            }

            return format(
                b,
                cap,
                n,
                "%s\n",
                info.name
            );
        }

        Result log_records(
            const void*,
            char* b,
            size_t cap,
            size_t& n
        ) {
            const auto history =
                kernel::log_history();

            return format(
                b,
                cap,
                n,
                "%llu\n",
                static_cast<unsigned long long>(
                    history.next - history.first
                )
            );
        }

        // ----------------------------------------
        // Processor information
        // ----------------------------------------

        Result cpu_count(
            const void*,
            char* b,
            size_t cap,
            size_t& n
        ) {
            return format(
                b,
                cap,
                n,
                "%u\n",
                unsigned(smp::count())
            );
        }

        Result cpu_online(
            const void*,
            char* b,
            size_t cap,
            size_t& n
        ) {
            unsigned count = 0;

            const uint32_t total =
                smp::count();

            for (uint32_t i = 0; i < total; ++i) {
                const auto* p =
                    smp::processor_at(i);

                if (p && p->state == smp::State::Online) {
                    ++count;
                }
            }

            return format(
                b,
                cap,
                n,
                "%u\n",
                count
            );
        }

        // ----------------------------------------
        // Physical memory information
        // ----------------------------------------

        Result free_pages(
            const void*,
            char* b,
            size_t cap,
            size_t& n
        ) {
            return format(
                b,
                cap,
                n,
                "%llu\n",
                static_cast<unsigned long long>(
                    memory::physical::free_pages()
                )
            );
        }

        Result free_low_pages(
            const void*,
            char* b,
            size_t cap,
            size_t& n
        ) {
            return format(
                b,
                cap,
                n,
                "%llu\n",
                static_cast<unsigned long long>(
                    memory::physical::free_low_pages()
                )
            );
        }

        Result page_size(
            const void*,
            char* b,
            size_t cap,
            size_t& n
        ) {
            return format(
                b,
                cap,
                n,
                "%llu\n",
                static_cast<unsigned long long>(
                    memory::physical::PAGE_SIZE
                )
            );
        }

        // ----------------------------------------
        // Input information
        // ----------------------------------------

        Result keyboards(
            const void*,
            char* b,
            size_t cap,
            size_t& n
        ) {
            return format(
                b,
                cap,
                n,
                "%zu\n",
                kernel::input::queue()
                    .statistics().keyboards
            );
        }

    }

    bool mount() {
        vf::Id kernel_dir{};
        vf::Id cpu_dir{};
        vf::Id memory_dir{};
        vf::Id input_dir{};

        return
            tree.directory(
                vf::ROOT,
                "kernel",
                kernel_dir
            )
            && tree.directory(
                vf::ROOT,
                "cpu",
                cpu_dir
            )
            && tree.directory(
                vf::ROOT,
                "memory",
                memory_dir
            )
            && tree.directory(
                vf::ROOT,
                "input",
                input_dir
            )

            && tree.file(
                kernel_dir,
                "name",
                name
            )
            && tree.file(
                kernel_dir,
                "uptime",
                uptime
            )
            && tree.file(
                kernel_dir,
                "clocksource",
                clocksource
            )
            && tree.file(
                kernel_dir,
                "log_records",
                log_records
            )

            && tree.file(
                cpu_dir,
                "count",
                cpu_count
            )
            && tree.file(
                cpu_dir,
                "online",
                cpu_online
            )

            && tree.file(
                memory_dir,
                "free_pages",
                free_pages
            )
            && tree.file(
                memory_dir,
                "free_low_pages",
                free_low_pages
            )
            && tree.file(
                memory_dir,
                "page_size",
                page_size
            )

            && tree.file(
                input_dir,
                "keyboards",
                keyboards
            )

            && tree.mount("sys");
    }

}