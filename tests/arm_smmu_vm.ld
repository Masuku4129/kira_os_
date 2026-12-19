ENTRY(_start)
SECTIONS {
 . = 0x40200000;
 .text : { *(.text.start) *(.text*) }
 .rodata : { *(.rodata*) }
 .data : { *(.data*) }
 .bss (NOLOAD) : ALIGN(16384) { __bss_start = .; *(.bss*) *(COMMON) . = ALIGN(8); __bss_end = .; }
 . = ALIGN(16);
 . += 0x4000;
 __stack_top = .;
}
