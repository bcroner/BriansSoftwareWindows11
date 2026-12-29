// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "idt.hpp"
#include "keyboard.hpp"
#include "mouse.hpp"
#include "pmm.hpp"
#include "vmm.hpp"
#include "vmm.hpp"
#include "ramfs.hpp"
#include "pe_exec.hpp"
#include "scheduler.hpp"
#include "usermode.hpp"
#include "ata.hpp"
#include "fat32.hpp"
#include "net.hpp"
#include "compositor.hpp"
#include "framebuffer.hpp"
#include <stdint.h>
#include <stddef.h>

namespace {

constexpr uint16_t COM1_PORT = 0x3F8;

inline void outb(uint16_t port, uint8_t val) {
    asm volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    asm volatile("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

void serial_init() {
    outb(COM1_PORT + 1, 0x00);
    outb(COM1_PORT + 3, 0x80);
    outb(COM1_PORT + 0, 0x03);
    outb(COM1_PORT + 1, 0x00);
    outb(COM1_PORT + 3, 0x03);
    outb(COM1_PORT + 2, 0xC7);
    outb(COM1_PORT + 4, 0x0B);
}

void serial_putc(char c) {
    while ((inb(COM1_PORT + 5) & 0x20) == 0) {}
    outb(COM1_PORT, static_cast<uint8_t>(c));
}

void serial_print(const char* str) {
    for (size_t i = 0; str[i] != '\0'; ++i) {
        if (str[i] == '\n') serial_putc('\r');
        serial_putc(str[i]);
    }
}

} // namespace

extern "C" void kmain(uint32_t multiboot_magic, uint64_t multiboot_info_addr) {
    serial_init();
    serial_print("\n[BOOT] BriansSoftwareWindows11 Pro x86_64 Kernel Starting...\n");

    if (multiboot_magic == 0x36D76289) {
        serial_print("[BOOT] Multiboot2 handshake verified (0x36D76289).\n");
    }

    BriansKernel::pmm_init(multiboot_info_addr);
    BriansKernel::vmm_init();
    BriansKernel::vmm_init();
    BriansKernel::usermode_init();
    BriansKernel::ramfs_init();
    BriansKernel::pe_install_sample_exe();
    BriansKernel::scheduler_init();
    if (BriansKernel::net_init()) { serial_print("[NET]  Intel E1000 NIC initialized.\n"); }

    if (BriansKernel::ata_init() && BriansKernel::fat32_mount_or_format()) {
        serial_print("[DISK] FAT32 Volume mounted on Primary ATA Master.\n");
    }

    BriansKernel::FramebufferInfo fb = BriansKernel::fb_init_from_multiboot2(multiboot_info_addr);
    if (fb.available) {
        serial_print("[GFX]  1280x720x32bpp Multi-Window Compositor active!\n");
        BriansKernel::compositor_init(fb);
        BriansKernel::compositor_render_all();
    }

    BriansKernel::idt_init();
    BriansKernel::keyboard_init(fb);
    BriansKernel::mouse_init(fb);

    serial_print("[INIT] Ring-3 PE32+, FAT32, and Multi-Window Desktop active.\n");

    while (true) {
        BriansKernel::scheduler_yield();
        asm volatile("hlt");
    }
}
