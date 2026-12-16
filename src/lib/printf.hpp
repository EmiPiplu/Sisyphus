#pragma once

#include <stdarg.h>

namespace kernel {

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