#pragma once

#include <arch/x86_64/interrupts/vectors.hpp>

#include <stdint.h>

extern "C" const uintptr_t sisyphus_isr_table[x86_64::vectors::COUNT];