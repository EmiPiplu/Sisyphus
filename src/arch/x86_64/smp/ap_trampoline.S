.section .rodata.ap_trampoline, "a", @progbits
.code16
.balign 4

.global ap_trampoline_start
.global ap_trampoline_marker
.global ap_trampoline_parameters
.global ap_trampoline_end

.set PM_CODE, 0x18
.set PM_DATA, 0x10
.set LM_CODE, 0x08
.set STACK_TOP, 4096

.set MSR_PAT, 0x277
.set MSR_EFER, 0xC0000080

ap_trampoline_start:
.Lstart:
    cli
    cld

    movw %cs, %ax
    movw %ax, %ds
    movw %ax, %ss
    movw $STACK_TOP, %sp

    movl $0x54535041, .Lmarker - .Lstart

    movzwl %ax, %ebx
    shll $4, %ebx

    movl %ebx, %eax
    addl $(.Lgdt - .Lstart), %eax
    movl %eax, .Lgdtr + 2 - .Lstart

    movl %ebx, %eax
    addl $(.Lprotected - .Lstart), %eax
    movl %eax, .Lpm_jump - .Lstart

    lgdtl .Lgdtr - .Lstart

    movl %cr0, %eax
    orl $1, %eax
    movl %eax, %cr0

    ljmpl *(.Lpm_jump - .Lstart)

.code32
.Lprotected:
    movw $PM_DATA, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    leal STACK_TOP(%ebx), %esp
    movw %ax, %fs
    movw %ax, %gs

    movl $0x32334D50, .Lmarker - .Lstart(%ebx)

    # Check that PAT matches the BSP.
    movl $MSR_PAT, %ecx
    rdmsr

    cmpl .Lparameters + 8 - .Lstart(%ebx), %eax
    jne .Lbad_pat

    cmpl .Lparameters + 12 - .Lstart(%ebx), %edx
    jne .Lbad_pat

    # Prepare the far pointer for entering 64-bit code.
    movl %ebx, %eax
    addl $(.Llong - .Lstart), %eax
    movl %eax, .Llm_jump - .Lstart(%ebx)

    # CR4.PAE = 1 (four-level paging, no PCID).
    movl $0x20, %eax
    movl %eax, %cr4

    # Load the BSP-provided bootstrap PML4.
    movl .Lparameters - .Lstart(%ebx), %eax

    testl %eax, %eax
    jz .Lbad_cr3

    testl $0xFFF, %eax
    jnz .Lbad_cr3

    movl %eax, %cr3

    # EFER.LME and EFER.NXE.
    movl $MSR_EFER, %ecx
    rdmsr
    orl $0x900, %eax
    wrmsr

    # Activate paging and supervisor write protection.
    # Enable normal caching (clear CD and NW).
    movl %cr0, %eax
    andl $0x9FFFFFFF, %eax
    orl $0x80010000, %eax
    movl %eax, %cr0

    ljmpl *(.Llm_jump - .Lstart)(%ebx)

.Lbad_pat:
    movl $0x21544150, .Lmarker - .Lstart(%ebx)
    jmp .Lhalt32

.Lbad_cr3:
    movl $0x21335243, .Lmarker - .Lstart(%ebx)

.Lhalt32:
    hlt
    jmp .Lhalt32

.code64
.Llong:
    # Normalise the upper half of RBX.
    movl %ebx, %ebx

    leaq STACK_TOP(%rbx), %rsp
    xorq %rbp, %rbp

    movl $0x34364D4C, .Lmarker - .Lstart(%rbx)

    # Permanent stack.
    movq .Lparameters + 16 - .Lstart(%rbx), %rsp

    # First C++ function argument: AP context.
    movq .Lparameters + 24 - .Lstart(%rbx), %rdi

    # Second C++ function argument: kernel CR3.
    movq .Lparameters + 32 - .Lstart(%rbx), %rsi

    # Higher-half C++ entry address.
    movq .Lparameters + 40 - .Lstart(%rbx), %rax

    # Establish the System V ABI stack alignment.
    andq $-16, %rsp
    pushq $0

    jmp *%rax

.balign 8, 0
.Lgdt:
    .quad 0x0000000000000000
    .quad 0x00AF9B000000FFFF
    .quad 0x00CF93000000FFFF
    .quad 0x00CF9B000000FFFF
.Lgdt_end:

.Lgdtr:
    .word .Lgdt_end - .Lgdt - 1
    .long 0

.Lpm_jump:
    .long 0
    .word PM_CODE

.Llm_jump:
    .long 0
    .word LM_CODE

.balign 4, 0
ap_trampoline_marker:
.Lmarker:
    .long 0

.balign 8, 0
ap_trampoline_parameters:
.Lparameters:
    .long 0     # Bootstrap CR3
    .long 0     # Reserved
    .quad 0     # BSP's PAT
    .quad 0     # Permanent stack top
    .quad 0     # AP context pointer
    .quad 0     # Kernel CR3
    .quad 0     # Higher-half entry point

ap_trampoline_end:


.code64
.section .text, "ax", @progbits

.global ap_early_fault
.type ap_early_fault, @function

ap_early_fault:
    cli
1:
    hlt
    jmp 1b

.size ap_early_fault, . - ap_early_fault

.section .note.GNU-stack, "", @progbits