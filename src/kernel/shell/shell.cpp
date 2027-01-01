#include "shell.hpp"
#include "device_commands.hpp"
#include "fs_commands.hpp"

#include <stddef.h>
#include <stdint.h>

#include <kernel/log/log.hpp>
#include <kernel/input/input.hpp>
#include <kernel/input/layout.hpp>
#include <kernel/sched/scheduler.hpp>
#include <kernel/time/clocksource.hpp>
#include <kernel/time/wallclock.hpp>
#include <kernel/sync/output_guard.hpp>

#include <memory/physical.hpp>
#include <arch/x86_64/smp/smp.hpp>

#include <kernel/power/power.hpp>

#include <graphics/console_raw.hpp>
#include <drivers/serial/serial.hpp>
#include <lib/printf.hpp>

namespace kernel::shell {

    namespace layout = input::layout;
    namespace console = graphics::console;
    namespace smp = x86_64::smp;

    static constexpr char PROMPT[] = "sisyphus> ";

    static constexpr size_t LINE_CAPACITY = 128;

    static constexpr uint64_t INPUT_SLEEP_NS =
        10'000'000ull;

    static bool started = false;

    struct Command {
        const char* name;
        const char* description;
        void (*run)(const char* args);
    };

    static void command_help(const char*);
    static void command_about(const char*);
    static void command_echo(const char*);
    static void command_clear(const char*);
    static void command_uptime(const char*);
    static void command_date(const char*);
    static void command_mem(const char*);
    static void command_cpus(const char*);
    static void command_input(const char*);
	static void command_reboot(const char*);
	static void command_shutdown(const char*);
	static void command_dmesg(const char*);
    static void command_s5info(const char*);

    static constexpr Command commands[] = {
        {
            "help",
            "List available commands",
            command_help
        },
        {
            "about",
            "About Sisyphus",
            command_about
        },
        {
            "echo",
            "Print supplied text",
            command_echo
        },
        {
            "clear",
            "Clear the console",
            command_clear
        },
        {
            "uptime",
            "Show monotonic uptime",
            command_uptime
        },
        {
            "date",
            "Show the wall clock",
            command_date
        },
        {
            "mem",
            "Show free physical memory",
            command_mem
        },
        {
            "cpus",
            "Show online processor count",
            command_cpus
        },
		{
			"lspci",
			"List PCI functions [page]",
			command_lspci
		},
		{
			"lsusb",
			"List USB devices [page]",
			command_lsusb
		},
		{
            "ls",
            "List directory [path]",
            command_ls
        },
        {
            "cd",
            "Change directory [path]",
            command_cd
        },
        {
            "pwd",
            "Print working directory",
            command_pwd
        },
        {
            "cat",
            "Preview file <path>",
            command_cat
        },
		        {
            "readhex",
            "Read bytes <path> [1-256]",
            command_readhex
        },
        {
            "write",
            "Write text <path> <text>",
            command_write
        },
        {
            "input",
            "Show input queue statistics",
            command_input
        },
		{
			"dmesg",
			"Read kernel log [page|all]",
			command_dmesg
		},
		{
			"reboot",
			"Restart the machine",
			command_reboot
		},
		{
            "s5info",
            "Inspect static ACPI S5 data",
            command_s5info
        },
		{
			"shutdown",
			"Power off the machine",
			command_shutdown
		},
    };

    static bool equals(
        const char* a,
        const char* b
    ) {
        while (*a && *a == *b) {
            ++a;
            ++b;
        }

        return *a == *b;
    }

    // ----------------------------------------
    // Commands
    // ----------------------------------------

    static void command_help(const char*) {
        for (const auto& cmd : commands) {
            printf(
                "  %s - %s\n",
                cmd.name,
                cmd.description
            );
        }
    }

	static void command_dmesg(const char* args) {
		constexpr uint64_t PAGE_RECORDS = 16;

		unsigned page = 1;

		const bool all = equals(args, "all");

		// ----------------------------------------
		// Parse command arguments
		// ----------------------------------------

		if (*args && !all) {
			page = 0;

			while (*args >= '0' && *args <= '9') {
				const unsigned digit =
					unsigned(*args++ - '0');

				if (page > (UINT32_MAX - digit) / 10u) {
					printf("Usage: dmesg [page|all]\n");
					return;
				}

				page = page * 10u + digit;
			}

			while (*args == ' ') {
				++args;
			}

			if (*args || !page) {
				printf("Usage: dmesg [page|all]\n");
				return;
			}
		}

		// ----------------------------------------
		// Capture the current log boundaries
		// ----------------------------------------

		const auto range = log_history();

		const uint64_t count =
			range.next - range.first;

		if (!count) {
			printf("Kernel log is empty\n");
			return;
		}

		const uint64_t pages =
			(count - 1) / PAGE_RECORDS + 1;

		if (!all && page > pages) {
			printf(
				"No page %u (%llu pages available)\n",

				page,

				static_cast<unsigned long long>(
					pages
				)
			);

			return;
		}

		// ----------------------------------------
		// Calculate the requested sequence range
		// ----------------------------------------

		uint64_t begin = range.first;
		uint64_t end = range.next;

		if (!all) {
			end -= uint64_t(page - 1) * PAGE_RECORDS;

			if (end - begin > PAGE_RECORDS) {
				begin = end - PAGE_RECORDS;
			}
		}

		// ----------------------------------------
		// Display retained records
		// ----------------------------------------

		unsigned missed = 0;

		for (uint64_t seq = begin;
			seq < end;
			++seq) {

			LogRecord record{};

			if (!read_log_record(seq, record)) {
				++missed;
				continue;
			}

			// Normal printf, NOT KLog.
			// Replaying a record must not generate
			// another kernel log record.

			printf(
				"#%llu %s %s%s%s\n",

				static_cast<unsigned long long>(
					record.sequence
				),

				log_level_prefix(record.level),

				record.text,

				record.truncated
					? " [truncated]"
					: "",

				record.format_error
					? " [format error]"
					: ""
			);
		}

		// ----------------------------------------
		// Summary
		// ----------------------------------------

		if (missed) {
			printf(
				"%u records overwritten during listing\n",
				missed
			);
		}

		if (!all) {
			printf(
				"Page %u/%llu (newest page first)\n",

				page,

				static_cast<unsigned long long>(
					pages
				)
			);
		}

		printf(
			"%llu/%zu records retained; "
			"%llu overwritten\n",

			static_cast<unsigned long long>(
				count
			),

			LOG_HISTORY_CAPACITY,

			static_cast<unsigned long long>(
				range.first
			)
		);
	}

    static void command_about(const char*) {
        printf(
            "Sisyphus kernel recovery shell\n"
        );

        printf(
            "The boulder is still rolling.\n"
        );
    }

    static void command_echo(const char* args) {
        printf("%s\n", args);
    }

    static void command_clear(const char*) {
        output::Guard guard;

        console::raw::clear();

        serial::raw::write("\x1b[2J\x1b[H");
    }

    static void command_uptime(const char*) {
        if (!time::available()) {
            printf("Monotonic clock unavailable\n");
            return;
        }

        const uint64_t ns =
            time::monotonic_ns();

        if (!time::healthy()) {
            printf("Monotonic clock unhealthy\n");
            return;
        }

        printf(
            "Uptime: %llu.%03llu seconds\n",
            static_cast<unsigned long long>(
                ns / 1'000'000'000ull
            ),
            static_cast<unsigned long long>(
                (ns / 1'000'000ull) % 1000
            )
        );
    }

    static void command_date(const char*) {
        time::DateTime dt {};

        if (!time::wallclock::now(dt)) {
            printf("Wall clock unavailable\n");
            return;
        }

        printf(
            "%04u-%02u-%02u %02u:%02u:%02u\n",
            unsigned(dt.year),
            unsigned(dt.month),
            unsigned(dt.day),
            unsigned(dt.hour),
            unsigned(dt.minute),
            unsigned(dt.second)
        );
    }

    static void command_mem(const char*) {
        const uint64_t pages =
            memory::physical::free_pages();

        const uint64_t bytes =
            pages * memory::physical::PAGE_SIZE;

        printf(
            "Free physical pages: %llu\n",
            static_cast<unsigned long long>(pages)
        );

        printf(
            "Free physical memory: %llu MiB\n",
            static_cast<unsigned long long>(
                bytes / (1024ull * 1024ull)
            )
        );
    }

    static void command_cpus(const char*) {
        const uint32_t total = smp::count();

        uint32_t online = 0;

        for (uint32_t i = 0; i < total; ++i) {
            const auto* cpu =
                smp::processor_at(i);

            if (cpu &&
                cpu->state == smp::State::Online) {

                ++online;
            }
        }

        printf(
            "Processors online: %u/%u\n",
            unsigned(online),
            unsigned(total)
        );
    }

    static void command_input(const char*) {
        const auto stats =
            input::queue().statistics();

        printf(
            "Keyboards: %zu\n",
            stats.keyboards
        );

        printf(
            "Pending events: %zu/%zu\n",
            stats.pending,
            input::QUEUE_CAPACITY
        );

        printf(
            "Generated events: %llu\n",
            static_cast<unsigned long long>(
                stats.generated
            )
        );

        printf(
            "Dropped events: %llu\n",
            static_cast<unsigned long long>(
                stats.dropped
            )
        );
    }

	static void command_reboot(const char* args) {
		if (*args) {
			printf("Usage: reboot\n");
			return;
		}

		if (const char* error = power::reboot()) {
			printf(
				"Reboot unavailable: %s\n",
				error
			);
		}
	}

	static void command_s5info(const char* args) {
        if (*args) {
            printf("Usage: s5info\n");
            return;
        }

        power::s5info();
    }

	static void command_shutdown(const char* args) {
		if (*args) {
			printf("Usage: shutdown\n");
			return;
		}

		if (const char* error = power::shutdown()) {
			printf(
				"Shutdown unavailable: %s\n",
				error
			);
		}
	}

    // ----------------------------------------
    // Command dispatch
    // ----------------------------------------

    static void execute(char* line) {
        // Skip leading spaces.
        while (*line == ' ') {
            ++line;
        }

        // Empty command.
        if (!*line) {
            return;
        }

        // Find the end of the command name.
        char* args = line;

        while (*args && *args != ' ') {
            ++args;
        }

        // Separate the command from its arguments.
        if (*args) {
            *args++ = '\0';

            while (*args == ' ') {
                ++args;
            }
        }

        for (const auto& cmd : commands) {
            if (equals(line, cmd.name)) {
                cmd.run(args);
                return;
            }
        }

        printf(
            "Unknown command: %s\n",
            line
        );
    }

    // ----------------------------------------
    // Line editor
    // ----------------------------------------

    static size_t line_limit() {
        constexpr size_t prompt_length =
            sizeof(PROMPT) - 1;

        const uint32_t cols =
            console::columns();

        if (!console::available()) {
            return LINE_CAPACITY - 1;
        }

        if (cols <= prompt_length + 1) {
            return 0;
        }

        const size_t room =
            cols - prompt_length - 1;

        return room < LINE_CAPACITY - 1
            ? room
            : LINE_CAPACITY - 1;
    }

    static void erase_character() {
        output::Guard guard;

        console::raw::put_char('\b');

        serial::raw::write("\b \b");
    }

    // ----------------------------------------
    // Shell thread
    // ----------------------------------------

	static void shell_thread() {
		// The shell now owns ordinary framebuffer
		// console output.

		set_log_console_enabled(false);

		char line[LINE_CAPACITY] {};

        size_t length = 0;

        const size_t limit = line_limit();

        printf(
            "\nSisyphus recovery shell\n"
            "Type 'help' for commands.\n"
        );

        printf("%s", PROMPT);

        for (;;) {
            input::KeyEvent event {};

            if (!input::queue().try_pop(event)) {

                if (!scheduler::sleep_for_ns(
                        INPUT_SLEEP_NS
                    )) {

                    scheduler::yield();
                }

                continue;
            }

            const auto translated =
                layout::translate_uk(event);

            if (translated.kind ==
                layout::Kind::Ignored) {

                continue;
            }

            if (translated.kind ==
                layout::Kind::Special) {

                // Ctrl+C: abandon current input.
                if (event.action ==
                        input::KeyAction::Press &&
                    event.key == input::Key::C &&
                    (event.modifiers &
                        input::modifier::CONTROL)) {

                    length = 0;
                    line[0] = '\0';

                    printf("^C\n%s", PROMPT);

                // Backspace: remove one character.
                } else if (
                    translated.key ==
                        input::Key::Backspace
                ) {

                    if (length != 0) {
                        line[--length] = '\0';

                        erase_character();
                    }

                // Enter: execute the command.
                } else if (
                    translated.key ==
                        input::Key::Enter &&
                    event.action ==
                        input::KeyAction::Press
                ) {

                    printf("\n");

                    execute(line);

                    length = 0;
                    line[0] = '\0';

                    printf("%s", PROMPT);
                }

                continue;
            }

            // Initially support printable ASCII.
            if (translated.kind ==
                    layout::Kind::Text &&
                translated.codepoint >= U' ' &&
                translated.codepoint <= U'~' &&
                length < limit) {

                const char c =
                    static_cast<char>(
                        translated.codepoint
                    );

                line[length++] = c;
                line[length] = '\0';

                printf("%c", int(c));
            }
        }
    }

    // ----------------------------------------
    // Public interface
    // ----------------------------------------

    bool start() {
        if (started || line_limit() == 0) {
            return false;
        }

        if (scheduler::create(shell_thread) ==
            scheduler::INVALID_THREAD) {

            return false;
        }

        started = true;

        return true;
    }

}