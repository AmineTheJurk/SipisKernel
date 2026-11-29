/* Entry stubs for vectors 0-47 (exceptions and hardware IRQs) */
.section .text

.macro STUB num
isr\num:
    /* These exceptions push an error code themselves; others get a dummy. */
    .if (\num == 8) || (\num >= 10 && \num <= 14) || (\num == 17) || (\num == 21) || (\num == 29) || (\num == 30)
    .else
    pushl $0
    .endif
    pushl $\num
    jmp isr_common
.endm

.altmacro
.set i, 0
.rept 48
    STUB %i
    .set i, i + 1
.endr

isr_common:
    pusha
    push %ds
    push %es
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    cld
    mov %esp, %eax              /* pointer to struct regs */
    mov %esp, %ebx
    and $-16, %esp
    sub $12, %esp
    push %eax
    call isr_handler
    mov %ebx, %esp
    pop %es
    pop %ds
    popa
    add $8, %esp                /* vector and error code */
    iret

.macro ENTRY num
    .long isr\num
.endm

.section .rodata
.align 4
.global isr_table
isr_table:
.set i, 0
.rept 48
    ENTRY %i
    .set i, i + 1
.endr

.section .note.GNU-stack, "", @progbits
