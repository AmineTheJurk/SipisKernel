ENTRY(_start)

SECTIONS
{
    . = 0x400000;
    .text : { *(.text*) }
    .rodata : ALIGN(4K) { *(.rodata*) }
    .data : ALIGN(4K) { *(.data*) }
    .bss : { *(COMMON) *(.bss*) }
    /DISCARD/ : { *(.note*) *(.comment) *(.eh_frame) }
}
