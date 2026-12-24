#pragma once

#include <stdint.h>
#include <stddef.h>

namespace x86_64 {

    struct ExceptionFrame {
        uint64_t cr2;

        uint64_t r15;
        uint64_t r14;
        uint64_t r13;
        uint64_t r12;
        uint64_t r11;
        uint64_t r10;
        uint64_t r9;
        uint64_t r8;

        uint64_t rdi;
        uint64_t rsi;
        uint64_t rbp;
        uint64_t rbx;
        uint64_t rdx;
        uint64_t rcx;
        uint64_t rax;

        uint64_t vector;
        uint64_t error_code;

        uint64_t rip;
        uint64_t cs;
        uint64_t rflags;

        uint64_t rsp;
        uint64_t ss;
    };

    static_assert(sizeof(ExceptionFrame) == 184);

    static_assert(offsetof(ExceptionFrame, cr2) == 0);
    static_assert(offsetof(ExceptionFrame, rax) == 120);
    static_assert(offsetof(ExceptionFrame, vector) == 128);
    static_assert(offsetof(ExceptionFrame, error_code) == 136);
    static_assert(offsetof(ExceptionFrame, rip) == 144);
    static_assert(offsetof(ExceptionFrame, rsp) == 168);
    static_assert(offsetof(ExceptionFrame, ss) == 176);



}