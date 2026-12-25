#pragma once

#include <stdint.h>

namespace x86_64::vectors {

#define SISYPHUS_LIMIT(name, value) inline constexpr unsigned name{value};
#define SISYPHUS_EXCEPTION(name, value, error) inline constexpr uint8_t name{value};
#define SISYPHUS_VECTOR(name, value) inline constexpr uint8_t name{value};

#include "vectors.def"

#undef SISYPHUS_LIMIT
#undef SISYPHUS_EXCEPTION
#undef SISYPHUS_VECTOR

    consteval bool valid_inventory() {
        bool used[COUNT] {};

#define SISYPHUS_LIMIT(name, value)
#define SISYPHUS_EXCEPTION(name, value, error) \
        if (name >= EXCEPTION_LIMIT || used[name]) return false; \
        used[name] = true;
#define SISYPHUS_VECTOR(name, value) \
        if (name < EXCEPTION_LIMIT || used[name]) return false; \
        used[name] = true;

#include "vectors.def"

#undef SISYPHUS_LIMIT
#undef SISYPHUS_EXCEPTION
#undef SISYPHUS_VECTOR

        return true;
    }

    static_assert(COUNT == 256 && EXCEPTION_LIMIT == 32);
    static_assert(valid_inventory(), "Invalid interrupt vector inventory");

}
