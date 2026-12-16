#pragma once

#include <stddef.h>

extern "C" {

    size_t strlen(const char* text);

    int strcmp(
        const char* first,
        const char* second
    );

    int strncmp(
        const char* first,
        const char* second,
        size_t count
    );

}