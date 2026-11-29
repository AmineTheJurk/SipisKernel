ENTRY(_start)

SECTIONS
{
    . = 1M;
    __kernel_start = .;

    .text : ALIGN(4K) { KEEP(*(.multiboot)) *(.text*) }
    .rodata : ALIGN(4K) { *(.rodata*) }
    .data : ALIGN(4K) { *(.data*) }
    .bss : ALIGN(4K) { *(COMMON) *(.bss*) }

    __kernel_end = .;
    /DISCARD/ : { *(.note*) *(.comment) *(.eh_frame) }
}

ASSERT(__kernel_end <= 4M, "kernel overlaps the ELF program area at 4 MiB")
