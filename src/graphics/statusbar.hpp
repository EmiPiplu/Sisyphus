#pragma once

#include <stdint.h>

namespace graphics::statusbar {

    uint32_t preferred_height();

    bool initialise();

    bool available();

    bool start();

}