/* Multiboot 1 entry point */
#include "generated/config.h"

#define MB_MAGIC 0x1BADB002
#ifdef CONFIG_FRAMEBUFFER
#define MB_FLAGS 0x00000007     /* page align, memory info, video mode */
#else
#define MB_FLAGS 0x00000003
#endif

.section .multiboot, "a"
.align 4
.long MB_MAGIC
.long MB_FLAGS
.long -(MB_MAGIC + MB_FLAGS)
#ifdef CONFIG_FRAMEBUFFER
.long 0, 0, 0, 0, 0             /* address fields, unused for ELF kernels */
.long 0                         /* linear graphics mode */
.long 800, 600, 32
#endif

.section .bss
.align 16
stack_bottom:
    .skip 16384
stack_top:

.section .text
.global _start
.type _start, @function
_start:
    cli
    cld
    mov $stack_top, %esp
    sub $8, %esp                /* keep the stack 16-byte aligned */
    push %ebx                   /* multiboot info */
    push %eax                   /* bootloader magic */
    call kmain
1:  cli
    hlt
    jmp 1b
.size _start, . - _start

.section .note.GNU-stack, "", @progbits
