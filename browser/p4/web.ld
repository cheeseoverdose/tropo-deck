/* The engine as a program of its own: what is only read (code and constants) and what is written lie apart, each to be put
   where there is room for it by whole pages (pack.py, main/p4/webload.c) */
ENTRY(web_engine)
SECTIONS
{
	. = 0x48000000;
	.text : { *(.text.hot .text.hot.*) *(.text .text.*) *(.gnu.linkonce.t.*) }
	.rodata : ALIGN(16) { *(.rodata .rodata.* .srodata .srodata.* .gnu.linkonce.r.*) *(.sdata2 .sdata2.*) . = ALIGN(16); }
	. = 0x4C000000;
	.data : { *(.data .data.* .sdata .sdata.* .gnu.linkonce.d.*) . = ALIGN(16); }
	.bss (NOLOAD) : ALIGN(16) { *(.sbss .sbss.* .bss .bss.* COMMON) . = ALIGN(16); }
	/DISCARD/ : { *(.eh_frame .eh_frame.* .eh_frame_hdr .comment .note .note.* .gcc_except_table .gcc_except_table.* .riscv.attributes .init_array .init_array.* .fini_array .fini_array.* .ctors .dtors .preinit_array) }
}
