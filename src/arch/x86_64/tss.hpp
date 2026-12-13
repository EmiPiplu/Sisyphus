#pragma once

#include <stdint.h>

namespace x86_64::tss {

    void init();
    bool verify();

    const char* stack_name(uint64_t address);

}