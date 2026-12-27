OUTPUT_ARCH(mips)
ENTRY(_start)
SECTIONS {
  . = 0x80400000;
  .text : { *(.text.entry) *(.text*) }
  .rodata : { *(.rodata*) }
  .data : { *(.data*) }
  .bss : { *(.bss*) *(COMMON) }
  /DISCARD/ : { *(.MIPS.abiflags) *(.reginfo) *(.comment) *(.pdr) *(.mdebug*) }
  ASSERT(. < 0x80401000, "Receiver exceeds reserved page")
  ASSERT(SIZEOF(.bss) == 0, "No uninitialized BSS allowed")
  ASSERT(SIZEOF(.data) == 0, "No initialized data allowed")
}
