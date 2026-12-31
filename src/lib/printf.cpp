#include "printf.hpp"
#include "string.hpp"

#include <stdint.h>
#include <limits.h>

#include <drivers/serial/serial.hpp>
#include <graphics/console.hpp>
#include <graphics/console_raw.hpp>
#include <kernel/sync/output_guard.hpp>

namespace kernel {

    struct Writer {
        OutputSink sink;
        void* context;

        int count = 0;
        bool failed = false;

        void put(char c) {
            if (count == INT_MAX) {
                failed = true;
                return;
            }

            sink(c, context);
            ++count;
        }

        void repeat(char c, size_t n) {
            while (n--) {
                put(c);
            }
        }
    };

    static void number(
        Writer& out,
        uint64_t value,
        unsigned base,
        bool uppercase,
        bool negative,
        unsigned width,
        bool zero,
        bool pointer = false
    ) {
        const char* digits = uppercase
            ? "0123456789ABCDEF"
            : "0123456789abcdef";

        char buffer[32];

        unsigned count = 0;

        do {
            buffer[count++] = digits[value % base];

            value /= base;
        } while (value);

        if (pointer) {
            while (count < 16) {
                buffer[count++] = '0';
            }
        }
        const unsigned prefix =
            pointer ? 2 : (negative ? 1 : 0);

        const unsigned total =
            count + prefix;

        const unsigned padding =
            width > total ? width - total : 0;

        if (!zero) {
            out.repeat(' ', padding);
        }

        if (pointer) {
            out.put('0');
            out.put('x');
        } else if (negative) {
            out.put('-');
        }

        if (zero) {
            out.repeat('0', padding);
        }

        while (count) {
            out.put(buffer[--count]);
        }
    }

    enum class Length {
        Default,
        Long,
        LongLong,
        Size
    };

    static uint64_t unsigned_arg(
        va_list& args,
        Length length
    ) {
        switch (length) {
            case Length::Long:
                return va_arg(args, unsigned long);

            case Length::LongLong:
                return va_arg(args, unsigned long long);

            case Length::Size:
                return va_arg(args, size_t);

            default:
                return va_arg(args, unsigned int);
        }
    }

    static int64_t signed_arg(
        va_list& args,
        Length length
    ) {
        switch (length) {
            case Length::Long:
                return va_arg(args, long);

            case Length::LongLong:
                return va_arg(args, long long);

            case Length::Size:
                return va_arg(args, ptrdiff_t);

            default:
                return va_arg(args, int);
        }
    }

    static bool format_impl(
        Writer& out,
        const char* fmt,
        va_list& args
    ) {
        while (*fmt && !out.failed) {
            if (*fmt != '%') {
                out.put(*fmt++);
                continue;
            }

            ++fmt;

            if (*fmt == '%') {
                out.put(*fmt++);
                continue;
            }
            const bool zero = *fmt == '0';

            if (zero) {
                ++fmt;
            }

            unsigned width = 0;

            while (*fmt >= '0' && *fmt <= '9') {
                width =
                    width * 10
                    + unsigned(*fmt++ - '0');

                if (width > 1024) {
                    return false;
                }
            }
            Length length = Length::Default;

            if (*fmt == 'l') {
                ++fmt;

                length = Length::Long;

                if (*fmt == 'l') {
                    ++fmt;

                    length = Length::LongLong;
                }
            } else if (*fmt == 'z') {
                ++fmt;

                length = Length::Size;
            }

            if (!*fmt) {
                return false;
            }

            const char spec = *fmt++;
            switch (spec) {
                case 'd':
                case 'i': {
                    const int64_t value =
                        signed_arg(args, length);

                    const bool negative =
                        value < 0;

                    const uint64_t bits =
                        static_cast<uint64_t>(value);

                    number(
                        out,
                        negative
                            ? uint64_t(0) - bits
                            : bits,
                        10,
                        false,
                        negative,
                        width,
                        zero
                    );

                    break;
                }
                case 'u':
                case 'x':
                case 'X':
                    number(
                        out,
                        unsigned_arg(args, length),
                        spec == 'u' ? 10 : 16,
                        spec == 'X',
                        false,
                        width,
                        zero
                    );

                    break;
                case 'p':
                    if (length != Length::Default ||
                        zero) {
                        return false;
                    }

                    number(
                        out,
                        reinterpret_cast<uintptr_t>(
                            va_arg(args, void*)
                        ),
                        16,
                        false,
                        false,
                        width,
                        false,
                        true
                    );

                    break;
                case 'c':
                    if (length != Length::Default ||
                        zero) {
                        return false;
                    }

                    if (width > 1) {
                        out.repeat(' ', width - 1);
                    }

                    out.put(
                        static_cast<char>(
                            va_arg(args, int)
                        )
                    );

                    break;
                case 's': {
                    if (length != Length::Default ||
                        zero) {
                        return false;
                    }

                    const char* text =
                        va_arg(args, const char*);

                    if (!text) {
                        text = "(null)";
                    }

                    const size_t n = strlen(text);

                    if (width > n) {
                        out.repeat(' ', width - n);
                    }

                    while (*text) {
                        out.put(*text++);
                    }

                    break;
                }
                default:
                    return false;
            }
        }

        return !out.failed;
    }

    int vformat(
        OutputSink sink,
        void* context,
        const char* format,
        va_list args
    ) {
        if (!sink || !format) {
            return -1;
        }

        Writer out {
            sink,
            context
        };

        va_list copy;

        va_copy(copy, args);

        const bool success =
            format_impl(out, format, copy);

        va_end(copy);

        return success ? out.count : -1;
    }

    static bool framebuffer_output_enabled = true;

	static void console_sink(char c, void*) {
		output::put_unlocked(c);
	}

	namespace output {

		void set_framebuffer_output(bool enabled) {
			Guard guard;

			framebuffer_output_enabled = enabled;
		}

		void put_unlocked(
			char c,
			bool mirror_framebuffer
		) {
			if (c == '\n') {
				serial::raw::put('\r');
			}

			serial::raw::put(c);

			if (mirror_framebuffer
				&& framebuffer_output_enabled
				&& graphics::console::raw::available()) {

				graphics::console::raw::put_char(c);
			}
		}

		void write_unlocked(
			const char* text,
			bool mirror_framebuffer
		) {
			while (*text) {
				put_unlocked(
					*text++,
					mirror_framebuffer
				);
			}
		}

		int vprintf_unlocked(
			const char* format,
			va_list args
		) {
			return vformat(
				console_sink,
				nullptr,
				format,
				args
			);
		}

	}

	int vprintf(
		const char* format,
		va_list args
	) {
		output::Guard guard;

		return output::vprintf_unlocked(
			format,
			args
		);
	}

    int printf(const char* format, ...) {
        va_list args;

        va_start(args, format);

        const int result =
            kernel::vprintf(format, args);

        va_end(args);

        return result;
    }


}