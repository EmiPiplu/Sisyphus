#pragma once

#include <stdarg.h>

namespace kernel {

	namespace output {

		// Acquires output::Guard internally.
		void set_framebuffer_output(bool enabled);

		// Caller must already hold output::Guard.

		void put_unlocked(
			char c,
			bool mirror_framebuffer = true
		);

		void write_unlocked(
			const char* text,
			bool mirror_framebuffer = true
		);

		int vprintf_unlocked(
			const char* format,
			va_list args
		) __attribute__((format(printf, 1, 0)));

	}

    using OutputSink = void (*)(char, void*);

    int vformat(
        OutputSink sink,
        void* context,
        const char* format,
        va_list args
    );

    int vprintf(
        const char* format,
        va_list args
    ) __attribute__((format(printf, 1, 0)));

    int printf(
        const char* format,
        ...
    ) __attribute__((format(printf, 1, 2)));

}