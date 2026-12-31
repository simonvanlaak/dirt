/* Two segments at fixed addresses, so the image needs no relocation. */
ENTRY(dirt_table)
PHDRS { rx PT_LOAD FLAGS(5); rw PT_LOAD FLAGS(6); }
SECTIONS {
  . = 0x10000000;
  .rx : { KEEP(*(.dirt_table)) *(.text .text.*) *(.rodata .rodata.*) *(.data.rel.ro .data.rel.ro.*) } :rx
  . = ALIGN(4096);
  image_rw = .;
  .rw : { *(.data .data.*) . = ALIGN(64); } :rw
  image_data_end = .;
  .bss : { *(.bss .bss.*) *(COMMON) } :rw
  image_end = .;
  .init_array : { *(.init_array .init_array.* .ctors .ctors.*) }
  .tdata : { *(.tdata .tdata.* .tbss .tbss.*) }
  .got : { *(.got .got.*) }
  ASSERT(SIZEOF(.init_array) == 0, "the image may not have constructors")
  ASSERT(SIZEOF(.tdata) == 0, "the image may not have thread-local data")
  ASSERT(SIZEOF(.got) == 0, "the image may not have a GOT")
  /DISCARD/ : { *(.fini_array .fini_array.*) *(.eh_frame* .comment .note* .debug* .gcc_except_table*) }
}
