#include "string.hpp"

extern "C" size_t strlen(const char* text) {
    size_t length = 0;

    while (text[length]) {
        ++length;
    }

    return length;
}

extern "C" int strcmp(
    const char* first,
    const char* second
) {
    while (*first && *first == *second) {
        ++first;
        ++second;
    }

    return static_cast<unsigned char>(*first)
        - static_cast<unsigned char>(*second);
}

extern "C" int strncmp(
    const char* first,
    const char* second,
    size_t count
) {
    for (size_t i = 0; i < count; ++i) {
        const auto a =
            static_cast<unsigned char>(first[i]);

        const auto b =
            static_cast<unsigned char>(second[i]);

        if (a != b) {
            return int(a) - int(b);
        }

        if (a == 0) {
            return 0;
        }
    }

    return 0;
}