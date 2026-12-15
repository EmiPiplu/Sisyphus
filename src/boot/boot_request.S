.section .note.sentinel,"",@note
.balign 4

/* ELF note header */
.long 9
.long 32
.long 0x53425032

/* Note owner */
.asciz "SENTINEL"
.balign 4, 0

/* Sentinel boot request descriptor */
.short 2          /* Protocol major */
.short 0          /* Minimum minor */
.long 1           /* x86-64, four-level paging */

.quad (1 << 8)           /* Required tags */
.quad 0           /* Required features */
.quad (1 << 7)    /* Optional framebuffer */

.balign 4, 0