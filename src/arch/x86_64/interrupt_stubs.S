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

        # Preserve the original interrupt frame address.
        movq %rsp, %r12

        # Pass the interrupt frame to C++.
        movq %rsp, %rdi

        # Satisfy the System V ABI stack alignment.
        andq $-16, %rsp

        call sisyphus_interrupt_dispatch

        # Restore the original stack pointer.
        movq %r12, %rsp

        # Discard the saved CR2 value.
        addq $8, %rsp

        # Restore the interrupted general-purpose registers.
        popq %r15
        popq %r14
        popq %r13
        popq %r12
        popq %r11
        popq %r10
        popq %r9
        popq %r8

        popq %rdi
        popq %rsi
        popq %rbp
        popq %rbx
        popq %rdx
        popq %rcx
        popq %rax

        # Discard the vector and error code.
        addq $16, %rsp

        # Resume interrupted execution.
        iretq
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