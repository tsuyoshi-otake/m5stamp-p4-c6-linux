ENTRY(_start)
SECTIONS {
 .text 0 : { LONG(0); *(.text .text.*) . = ALIGN(64); }
 .data : { *(.got.plt) *(.got) LONG(0xffffffff); . = ALIGN(16); *(.rodata .rodata.*) *(.data .data.*) *(.sdata .sdata.*) . = ALIGN(16); }
 .bss : { *(.bss .bss.* .sbss .sbss.* COMMON) . = ALIGN(16); }
 /DISCARD/ : { *(.eh_frame*) *(.comment*) }
}
