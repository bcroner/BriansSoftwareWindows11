// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "keyboard.hpp"
#include <stddef.h>

namespace {

BriansKernel::FramebufferInfo g_fb{};

constexpr uint32_t TERM_X = (1280 - 760) / 2 + 16;
constexpr uint32_t TERM_Y = (720 - 460) / 2 - 20 + 48;
constexpr size_t   TERM_COLS = 90;
constexpr size_t   TERM_ROWS = 24;
constexpr uint32_t FG_COLOR = 0xFFE2E8F0;
constexpr uint32_t BG_COLOR = 0xFF0F172A;

size_t g_cursorRow = 0;
size_t g_cursorCol = 0;
bool   g_shiftDown = false;

constexpr size_t CMD_BUF_SIZE = 128;
char   g_cmdBuf[CMD_BUF_SIZE];
size_t g_cmdLen = 0;

inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    asm volatile("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

inline void outb(uint16_t port, uint8_t val) {
    asm volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

bool str_eq(const char* a, const char* b) {
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) return false;
        ++i;
    }
    return a[i] == b[i];
}

void draw_cursor(bool visible) {
    if (!g_fb.available) return;
    uint32_t px = TERM_X + static_cast<uint32_t>(g_cursorCol) * 8;
    uint32_t py = TERM_Y + static_cast<uint32_t>(g_cursorRow) * 16 + 13;
    BriansKernel::fb_fill_rect(g_fb, px, py, 8, 2, visible ? 0xFF38B6FF : BG_COLOR);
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
        BriansKernel::console_print("  sysinfo  - Show CPU, IDT & Framebuffer specs\n");
        BriansKernel::console_print("  cls      - Clear terminal screen\n");
        BriansKernel::console_print("  reboot   - Trigger system reset via 8042 controller\n");
    } else if (str_eq(g_cmdBuf, "ver")) {
        BriansKernel::console_print("BriansSoftwareWindows11 Pro [Version 0.1.0-AGPLv3]\n");
    } else if (str_eq(g_cmdBuf, "sysinfo")) {
        BriansKernel::console_print("Architecture : x86_64 Long Mode (4GiB Identity Paging)\n");
        BriansKernel::console_print("Display      : 1280x720x32bpp Linear Framebuffer + 8x16 Bitmap Font\n");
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
        BriansKernel::console_print("' is not recognized. Type 'help'.\n");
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
    if (g_fb.available) {
        fb_fill_rect(g_fb, TERM_X - 8, TERM_Y - 4, TERM_COLS * 8 + 16, TERM_ROWS * 16 + 8, BG_COLOR);
    }
    g_cursorRow = 0;
    g_cursorCol = 0;
    draw_cursor(true);
}

void console_putchar(char c) {
    draw_cursor(false);

    if (c == '\n') {
        g_cursorCol = 0;
        ++g_cursorRow;
        if (g_cursorRow >= TERM_ROWS) {
            console_clear();
        }
    } else if (c == '\b') {
        if (g_cursorCol > 5) {
            --g_cursorCol;
            fb_draw_char(g_fb, TERM_X + static_cast<uint32_t>(g_cursorCol) * 8,
                         TERM_Y + static_cast<uint32_t>(g_cursorRow) * 16, ' ', FG_COLOR, BG_COLOR);
        }
    } else {
        fb_draw_char(g_fb, TERM_X + static_cast<uint32_t>(g_cursorCol) * 8,
                     TERM_Y + static_cast<uint32_t>(g_cursorRow) * 16, c, FG_COLOR, BG_COLOR);
        ++g_cursorCol;
        if (g_cursorCol >= TERM_COLS) {
            g_cursorCol = 0;
            ++g_cursorRow;
            if (g_cursorRow >= TERM_ROWS) {
                console_clear();
            }
        }
    }

    draw_cursor(true);
}

void console_print(const char* str) {
    for (size_t i = 0; str[i] != '\0'; ++i) {
        console_putchar(str[i]);
    }
}

void keyboard_init(const FramebufferInfo& fb) {
    g_fb = fb;
    while (inb(0x64) & 0x01) {
        (void)inb(0x60);
    }
    console_clear();
    console_print("BriansSoftwareWindows11 Pro [Kernel v0.1.0 - x86_64 Long Mode]\n");
    console_print("(c) 2026 Brian Croner / Brians Software. Licensed under GNU AGPL-3.0-or-later.\n\n");
    console_print("[OK] 1280x720x32bpp Linear Framebuffer & 8x16 Bitmap Font Active\n");
    console_print("[OK] 64-bit IDT & PS/2 Keyboard Driver Ready. Type 'help' below.\n\n");
    print_prompt();
}

void keyboard_handle_irq() {
    uint8_t scancode = inb(0x60);

    if (scancode == 0x2A || scancode == 0x36) {
        g_shiftDown = true;
        return;
    }
    if (scancode == 0xAA || scancode == 0xB6) {
        g_shiftDown = false;
        return;
    }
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
