.pushsection .text
    .altmacro

    .macro ISR n

    .Lisr\n:

        .if (\n != 8) && (\n != 10) && (\n != 11) && (\n != 12) && (\n != 13) && (\n != 14) && (\n != 17) && (\n != 21) && (\n != 29) && (\n != 30)

            pushq $0

        .endif

        pushq $\n
        jmp .Lisr_common

    .endm

    .set vec, 0

    .rept 256
        ISR %vec
        .set vec, vec + 1
    .endr

    .Lisr_common:

        cli
        cld

        pushq %rax
        pushq %rcx
        pushq %rdx
        pushq %rbx
        pushq %rbp
        pushq %rsi
        pushq %rdi

        pushq %r8
        pushq %r9
        pushq %r10
        pushq %r11
        pushq %r12
        pushq %r13
        pushq %r14
        pushq %r15

        movq %cr2, %rax
        pushq %rax

        movq %rsp, %rdi
        andq $-16, %rsp

        call sisyphus_exception_handler

    1:
        cli
        hlt
        jmp 1b

    .purgem ISR
    .popsection

    .pushsection .rodata
    .balign 8

    .global sisyphus_isr_table

    sisyphus_isr_table:

    .macro ISR_PTR n
        .quad .Lisr\n
    .endm

    .set vec, 0

    .rept 256
        ISR_PTR %vec
        .set vec, vec + 1
    .endr

    .purgem ISR_PTR
    .noaltmacro
    .popsection

    .section .note.GNU-stack,"",@progbits