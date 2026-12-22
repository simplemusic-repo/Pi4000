SECTIONS
{
    . = 0;
    .text   : { *start.o(.text) *(.text*) }
    .rodata : { *(.rodata*) }
    .data   : { *(.data*) }
    .bss    : { *(.bss*) *(COMMON) }
    .endskip : { *(.endskip) }
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
