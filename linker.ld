OUTPUT_FORMAT(elf64-x86-64)
ENTRY(kernel_main)

KERNEL_VIRTUAL  = 0xFFFFFFFF80000000;
KERNEL_PHYSICAL = 0x00100000;

PHDRS
{
    text    PT_LOAD FLAGS(5);
    rodata  PT_LOAD FLAGS(4);
    data    PT_LOAD FLAGS(6);
    request PT_NOTE FLAGS(4);
}

SECTIONS
{
    . = KERNEL_VIRTUAL;

    .text ALIGN(4096) :
        AT(ADDR(.text) - KERNEL_VIRTUAL + KERNEL_PHYSICAL)
    {
        *(.text .text.*)
    } :text

    .rodata ALIGN(4096) :
        AT(ADDR(.rodata) - KERNEL_VIRTUAL + KERNEL_PHYSICAL)
    {
        *(.rodata .rodata.*)
    } :rodata

    .data ALIGN(4096) :
        AT(ADDR(.data) - KERNEL_VIRTUAL + KERNEL_PHYSICAL)
    {
        *(.data .data.*)
    } :data

    .bss ALIGN(4096) (NOLOAD) :
        AT(ADDR(.bss) - KERNEL_VIRTUAL + KERNEL_PHYSICAL)
    {
        *(.bss .bss.*)
        *(COMMON)
    } :data

    .note.sentinel 0 :
    {
        KEEP(*(.note.sentinel))
    } :request

    /DISCARD/ :
    {
        *(.eh_frame*)
        *(.comment)
        *(.note.GNU-stack)
    }
}