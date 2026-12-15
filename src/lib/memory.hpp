#pragma once

#include <stddef.h>

extern "C" {

    void* memcpy(
        void* destination,
        const void* source,
        size_t count
    );

    void* memset(
        void* destination,
        int value,
        size_t count
    );

    void* memmove(
        void* destination,
        const void* source,
        size_t count
    );

    int memcmp(
        const void* first,
        const void* second,
        size_t count
    );

}