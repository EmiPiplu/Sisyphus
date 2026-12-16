#pragma once

#include <stddef.h>
#include <stdint.h>

namespace initrd {

    struct File {
        const uint8_t* data;
        size_t size;
    };

    bool mount(
        const void* data,
        size_t size
    );

    bool available();

    bool find(
        const char* path,
        File& out
    );

}