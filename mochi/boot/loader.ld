/* Linked at 128 MB so that 0x100000 upwards is free for the kernel. */
ENTRY(_start)
SECTIONS
{
	. = 0x08000000;
	.text   : { *(.multiboot) *(.text*) }
	.rodata : { *(.rodata*) }
	.data   : { *(.data*) }
	.bss    : { *(.bss*) *(COMMON) }
	/DISCARD/ : { *(.note*) *(.eh_frame*) *(.comment*) }
}
