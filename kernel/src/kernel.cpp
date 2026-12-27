// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "idt.hpp"
#include "keyboard.hpp"
#include <stdint.h>
#include <stddef.h>

namespace {

constexpr uint16_t COM1_PORT = 0x3F8;
volatile uint16_t* const VGA_BUFFER = reinterpret_cast<volatile uint16_t*>(0xB8000);
constexpr size_t VGA_COLS = 80;
constexpr size_t VGA_ROWS = 25;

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

void vga_clear_all(uint8_t color) {
    uint16_t blank = (static_cast<uint16_t>(color) << 8) | ' ';
    for (size_t i = 0; i < VGA_COLS * VGA_ROWS; ++i) {
        VGA_BUFFER[i] = blank;
    }
}

void vga_write_line(size_t row, const char* str, uint8_t color) {
    if (row >= VGA_ROWS) return;
    for (size_t col = 0; str[col] != '\0' && col < VGA_COLS; ++col) {
        VGA_BUFFER[row * VGA_COLS + col] =
            (static_cast<uint16_t>(color) << 8) | static_cast<uint8_t>(str[col]);
    }
}

} // namespace

extern "C" void kmain(uint32_t multiboot_magic, uint64_t multiboot_info_addr) {
    (void)multiboot_info_addr;

    serial_init();
    serial_print("\n[BOOT] BriansSoftwareWindows11 Pro x86_64 Kernel Starting...\n");

    vga_clear_all(0x1F);
    vga_write_line(1, "================================================================================", 0x1B);
    vga_write_line(2, "  BriansSoftwareWindows11 Pro [Kernel v0.1.0 - x86_64 Long Mode]                ", 0x1F);
    vga_write_line(3, "  Copyright (C) 2026 Brian Croner / Brians Software (GNU AGPL-3.0-or-later)     ", 0x1E);
    vga_write_line(4, "================================================================================", 0x1B);

    if (multiboot_magic == 0x36D76289) {
        vga_write_line(6, "[OK] Multiboot2 Bootloader Handshake Verified", 0x1A);
    } else {
        vga_write_line(6, "[WARN] Non-Multiboot2 Boot Magic", 0x1C);
    }

    vga_write_line(7, "[OK] x86_64 Long Mode & 2MiB Identity Paging Active", 0x1A);
    vga_write_line(8, "[OK] COM1 Serial Telemetry Initialized", 0x1A);

    BriansKernel::idt_init();
    BriansKernel::keyboard_init();

    serial_print("[INIT] IDT & PS/2 Keyboard IRQ1 enabled. Interactive prompt ready.\n");

    while (true) {
        asm volatile("hlt");
    }
}
