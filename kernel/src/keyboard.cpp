// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "keyboard.hpp"
#include <stddef.h>

namespace {

volatile uint16_t* const VGA_BUFFER = reinterpret_cast<volatile uint16_t*>(0xB8000);
constexpr size_t VGA_COLS = 80;
constexpr size_t VGA_ROWS = 25;
constexpr uint8_t VGA_ATTR = 0x1F; // White on Blue

size_t g_cursorRow = 11;
size_t g_cursorCol = 0;
bool g_shiftDown = false;

constexpr size_t CMD_BUF_SIZE = 128;
char g_cmdBuf[CMD_BUF_SIZE];
size_t g_cmdLen = 0;

inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    asm volatile("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

inline void outb(uint16_t port, uint8_t val) {
    asm volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

void update_hw_cursor() {
    uint16_t pos = static_cast<uint16_t>(g_cursorRow * VGA_COLS + g_cursorCol);
    outb(0x3D4, 0x0F);
    outb(0x3D5, static_cast<uint8_t>(pos & 0xFF));
    outb(0x3D4, 0x0E);
    outb(0x3D5, static_cast<uint8_t>((pos >> 8) & 0xFF));
}

void scroll_up() {
    for (size_t r = 6; r < VGA_ROWS - 1; ++r) {
        for (size_t c = 0; c < VGA_COLS; ++c) {
            VGA_BUFFER[r * VGA_COLS + c] = VGA_BUFFER[(r + 1) * VGA_COLS + c];
        }
    }
    uint16_t blank = (static_cast<uint16_t>(VGA_ATTR) << 8) | ' ';
    for (size_t c = 0; c < VGA_COLS; ++c) {
        VGA_BUFFER[(VGA_ROWS - 1) * VGA_COLS + c] = blank;
    }
    g_cursorRow = VGA_ROWS - 1;
}

bool str_eq(const char* a, const char* b) {
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) return false;
        ++i;
    }
    return a[i] == b[i];
}

void print_prompt() {
    BriansKernel::console_print("C:\\> ");
}

void execute_command() {
    g_cmdBuf[g_cmdLen] = '\0';
    BriansKernel::console_putchar('\n');

    if (g_cmdLen == 0) {
        print_prompt();
        return;
    }

    if (str_eq(g_cmdBuf, "help")) {
        BriansKernel::console_print("Available Commands:\n");
        BriansKernel::console_print("  help     - Show this command reference\n");
        BriansKernel::console_print("  ver      - Display BriansSoftwareWindows11 OS version\n");
        BriansKernel::console_print("  sysinfo  - Show CPU & Kernel subsystem status\n");
        BriansKernel::console_print("  cls      - Clear terminal screen\n");
        BriansKernel::console_print("  reboot   - Trigger system reset via 8042 controller\n");
    } else if (str_eq(g_cmdBuf, "ver")) {
        BriansKernel::console_print("BriansSoftwareWindows11 Pro [Version 0.1.0-AGPLv3]\n");
    } else if (str_eq(g_cmdBuf, "sysinfo")) {
        BriansKernel::console_print("Architecture : x86_64 Long Mode (2MiB Paging)\n");
        BriansKernel::console_print("Interrupts   : 64-bit IDT + 8259 PIC Active\n");
        BriansKernel::console_print("License      : GNU AGPL-3.0-or-later\n");
    } else if (str_eq(g_cmdBuf, "cls")) {
        BriansKernel::console_clear();
    } else if (str_eq(g_cmdBuf, "reboot")) {
        BriansKernel::console_print("Rebooting system...\n");
        outb(0x64, 0xFE);
    } else {
        BriansKernel::console_print("'");
        BriansKernel::console_print(g_cmdBuf);
        BriansKernel::console_print("' is not recognized as an internal command. Type 'help'.\n");
    }

    g_cmdLen = 0;
    print_prompt();
}

constexpr char SCANCODE_MAP[128] = {
    0,  27, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b',
    '\t', 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n',
    0, 'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`',
    0, '\\', 'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/', 0,
    '*', 0, ' '
};

constexpr char SCANCODE_SHIFT_MAP[128] = {
    0,  27, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b',
    '\t', 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n',
    0, 'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~',
    0, '|', 'Z', 'X', 'C', 'V', 'B', 'N', 'M', '<', '>', '?', 0,
    '*', 0, ' '
};

} // namespace

namespace BriansKernel {

void console_clear() {
    uint16_t blank = (static_cast<uint16_t>(VGA_ATTR) << 8) | ' ';
    for (size_t r = 6; r < VGA_ROWS; ++r) {
        for (size_t c = 0; c < VGA_COLS; ++c) {
            VGA_BUFFER[r * VGA_COLS + c] = blank;
        }
    }
    g_cursorRow = 6;
    g_cursorCol = 0;
    update_hw_cursor();
}

void console_putchar(char c) {
    if (c == '\n') {
        g_cursorCol = 0;
        ++g_cursorRow;
        if (g_cursorRow >= VGA_ROWS) scroll_up();
    } else if (c == '\b') {
        if (g_cursorCol > 4) { // Protect "C:\> " prompt
            --g_cursorCol;
            VGA_BUFFER[g_cursorRow * VGA_COLS + g_cursorCol] =
                (static_cast<uint16_t>(VGA_ATTR) << 8) | ' ';
        }
    } else {
        VGA_BUFFER[g_cursorRow * VGA_COLS + g_cursorCol] =
            (static_cast<uint16_t>(VGA_ATTR) << 8) | static_cast<uint8_t>(c);
        ++g_cursorCol;
        if (g_cursorCol >= VGA_COLS) {
            g_cursorCol = 0;
            ++g_cursorRow;
            if (g_cursorRow >= VGA_ROWS) scroll_up();
        }
    }
    update_hw_cursor();
}

void console_print(const char* str) {
    for (size_t i = 0; str[i] != '\0'; ++i) {
        console_putchar(str[i]);
    }
}

void keyboard_init() {
    // Flush any pending bytes in 8042 output buffer
    while (inb(0x64) & 0x01) {
        (void)inb(0x60);
    }
    console_print("[OK] 64-bit IDT & PS/2 Keyboard Driver Ready. Type 'help' below.\n\n");
    print_prompt();
}

void keyboard_handle_irq() {
    uint8_t scancode = inb(0x60);

    // Shift press/release (Left Shift = 0x2A, Right Shift = 0x36)
    if (scancode == 0x2A || scancode == 0x36) {
        g_shiftDown = true;
        return;
    }
    if (scancode == 0xAA || scancode == 0xB6) {
        g_shiftDown = false;
        return;
    }

    // Ignore key release events (bit 7 set)
    if (scancode & 0x80) return;

    if (scancode < 128) {
        char ch = g_shiftDown ? SCANCODE_SHIFT_MAP[scancode] : SCANCODE_MAP[scancode];
        if (ch == '\n') {
            execute_command();
        } else if (ch == '\b') {
            if (g_cmdLen > 0) {
                --g_cmdLen;
                console_putchar('\b');
            }
        } else if (ch >= ' ' && ch <= '~') {
            if (g_cmdLen < CMD_BUF_SIZE - 1) {
                g_cmdBuf[g_cmdLen++] = ch;
                console_putchar(ch);
            }
        }
    }
}

} // namespace BriansKernel
