ENTRY(_start)
SECTIONS {
 .text 0 : { LONG(0); *(.text .text.*) . = ALIGN(64); }
 .data : { *(.got.plt) *(.got) LONG(0xffffffff); . = ALIGN(16); *(.rodata .rodata.*) *(.data .data.*) *(.sdata .sdata.*)
 . = ALIGN(4); __preinit_array_start = .; *(.preinit_array) __preinit_array_end = .;
 __init_array_start = .; *(.init_array*) __init_array_end = .;
 __fini_array_start = .; *(.fini_array*) __fini_array_end = .;
 . = ALIGN(16); }
 .bss : { *(.bss .bss.* .sbss .sbss.* COMMON) . = ALIGN(16); }
 __global_pointer$ = ADDR(.data) + 0x800; _end = .; __end = .;
 /DISCARD/ : { *(.eh_frame*) *(.comment*) }
}
