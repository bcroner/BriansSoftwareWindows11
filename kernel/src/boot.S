// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

.set MULTIBOOT2_MAGIC,        0xE85250D6
.set MULTIBOOT2_ARCH_I386,    0
.set MULTIBOOT2_HEADER_LEN,   (multiboot_header_end - multiboot_header)
.set MULTIBOOT2_CHECKSUM,     -(MULTIBOOT2_MAGIC + MULTIBOOT2_ARCH_I386 + MULTIBOOT2_HEADER_LEN)

.section .multiboot2, "a"
.align 8
multiboot_header:
    .long MULTIBOOT2_MAGIC
    .long MULTIBOOT2_ARCH_I386
    .long MULTIBOOT2_HEADER_LEN
    .long MULTIBOOT2_CHECKSUM

    // Framebuffer tag (type = 5, flags = 0, size = 20, 1280x720x32)
    .align 8
    .short 5
    .short 0
    .long 20
    .long 1280
    .long 720
    .long 32

    // End tag
    .align 8
    .short 0
    .short 0
    .long 8
multiboot_header_end:

.section .bss
.align 4096
pml4_table:
    .skip 4096
pdpt_table:
    .skip 4096
pd_tables:
    .skip 4096 * 4

.align 16
stack_bottom:
    .skip 16384
stack_top:

.section .rodata
.align 8
gdt64:
    .quad 0x0000000000000000
    .quad (1<<43) | (1<<44) | (1<<47) | (1<<53)
    .quad (1<<44) | (1<<47) | (1<<41)
gdt64_pointer:
    .word . - gdt64 - 1
    .quad gdt64

.section .text
.code32
.global _start
.extern kmain

_start:
    cli
    mov $stack_top, %esp

    // Preserve Multiboot2 magic (EAX -> EDI) and info struct pointer (EBX -> ESI)
    mov %eax, %edi
    mov %ebx, %esi

    // Link PML4[0] -> pdpt_table
    mov $pdpt_table, %eax
    or $0x03, %eax
    mov %eax, pml4_table

    // Identity-map first 4 GiB using four 1 GiB-aligned Page Directories (2 MiB huge pages)
    // This covers high MMIO linear framebuffers (e.g., 0xFD000000)
    xor %ecx, %ecx
map_pdpt_loop:
    mov %ecx, %eax
    shl $12, %eax
    add $pd_tables, %eax
    or $0x03, %eax
    mov %eax, pdpt_table(,%ecx,8)
    inc %ecx
    cmp $4, %ecx
    jl map_pdpt_loop

    xor %ecx, %ecx
map_pd_loop:
    mov %ecx, %eax
    shl $21, %eax
    or $0x83, %eax
    mov %eax, pd_tables(,%ecx,8)
    inc %ecx
    cmp $2048, %ecx
    jl map_pd_loop

    // Enable PAE
    mov %cr4, %eax
    or $(1 << 5), %eax
    mov %eax, %cr4

    // Load PML4
    mov $pml4_table, %eax
    mov %eax, %cr3

    // Enable Long Mode (EFER.LME)
    mov $0xC0000080, %ecx
    rdmsr
    or $(1 << 8), %eax
    wrmsr

    // Enable Paging (CR0.PG)
    mov %cr0, %eax
    or $(1 << 31), %eax
    mov %eax, %cr0

    lgdt gdt64_pointer
    ljmp $0x08, $long_mode_entry

.code64
long_mode_entry:
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs
    mov %ax, %ss

    mov $stack_top, %rsp
    call kmain

halt_loop:
    hlt
    jmp halt_loop
