
.set exception_error_mask, 0

#define SISYPHUS_LIMIT(name, value) .equ name, value ;
#define SISYPHUS_EXCEPTION(name, value, error) .set exception_error_mask, exception_error_mask | ((error) << (value)) ;
#define SISYPHUS_VECTOR(name, value)

#include "vectors.def"

#undef SISYPHUS_LIMIT
#undef SISYPHUS_EXCEPTION
#undef SISYPHUS_VECTOR

.pushsection .text
    .altmacro

    .macro ISR n

    .Lisr\n:

        .if \n < EXCEPTION_LIMIT
            .if ((exception_error_mask >> \n) % 2) == 0
                pushq $0
            .endif
        .else
            pushq $0
        .endif

        pushq $\n
        jmp .Lisr_common

    .endm

    .set vec, 0

    .rept COUNT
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

        # Pass the interrupt frame to C++.
        movq %rsp, %rdi

        # Satisfy the System V ABI stack alignment.
        andq $-16, %rsp

        call sisyphus_interrupt_dispatch


		# Restore the selected interrupt frame.
		movq %rax, %rsp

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

    .rept COUNT
        ISR_PTR %vec
        .set vec, vec + 1
    .endr

    .purgem ISR_PTR
    .noaltmacro
    .popsection

    .section .note.GNU-stack,"",@progbits