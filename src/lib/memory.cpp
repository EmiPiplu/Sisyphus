#include "memory.hpp"

#include <stdint.h>

extern "C" void* memcpy(
    void* destination,
    const void* source,
    size_t count
) {
    auto* dst =
        static_cast<volatile uint8_t*>(destination);

    const auto* src =
        static_cast<const uint8_t*>(source);

    for (size_t i = 0; i < count; ++i) {
        dst[i] = src[i];
    }

    return destination;
}

extern "C" void* memset(
    void* destination,
    int value,
    size_t count
) {
    auto* dst =
        static_cast<volatile uint8_t*>(destination);

    const uint8_t byte =
        static_cast<uint8_t>(value);

    for (size_t i = 0; i < count; ++i) {
        dst[i] = byte;
    }

    return destination;
}

extern "C" void* memmove(
    void* destination,
    const void* source,
    size_t count
) {
    auto* dst =
        static_cast<volatile uint8_t*>(destination);

    const auto* src =
        static_cast<const uint8_t*>(source);

    if (destination == source || count == 0) {
        return destination;
    }

    const auto d =
        reinterpret_cast<uintptr_t>(destination);

    const auto s =
        reinterpret_cast<uintptr_t>(source);

    if (d > s && d - s < count) {
        for (size_t i = count; i != 0; --i) {
            dst[i - 1] = src[i - 1];
        }
    } else {
        for (size_t i = 0; i < count; ++i) {
            dst[i] = src[i];
        }
    }

    return destination;
}

extern "C" int memcmp(
    const void* first,
    const void* second,
    size_t count
) {
    const auto* a =
        static_cast<const uint8_t*>(first);

    const auto* b =
        static_cast<const uint8_t*>(second);

    for (size_t i = 0; i < count; ++i) {
        if (a[i] != b[i]) {
            return int(a[i]) - int(b[i]);
        }
    }

    return 0;
}