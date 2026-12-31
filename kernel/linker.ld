/* SPDX-License-Identifier: AGPL-3.0-or-later */
ENTRY(_start)

SECTIONS
{
    . = 1M;

    .boot ALIGN(4K) :
    {
        *(.multiboot2)
    }

    .text ALIGN(4K) :
    {
        *(.text*)
    }

    .rodata ALIGN(4K) :
    {
        *(.rodata*)
    }

    .data ALIGN(4K) :
    {
        *(.data*)
    }

    .bss ALIGN(4K) :
    {
        *(COMMON)
        *(.bss*)
    }

    __kernel_end = .;

    /DISCARD/ :
    {
        *(.comment)
        *(.note*)
        *(.eh_frame*)
    }
}
