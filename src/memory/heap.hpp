#pragma once

#include <stddef.h>
#include <stdint.h>

namespace memory::heap {

    bool init();

    void* allocate(size_t size);

    bool release(void* pointer);

    size_t mapped_bytes();

}