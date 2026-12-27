// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "keyboard.hpp"
#include "mouse.hpp"
#include "pmm.hpp"
#include "ramfs.hpp"
#include "pe_exec.hpp"
#include "scheduler.hpp"
#include "usermode.hpp"
#include "ata.hpp"
#include "explorer.hpp"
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
size_t g_promptLen = 5;
bool   g_shiftDown = false;
bool   g_startMenuOpen = false;
uint64_t g_ticks = 0;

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

size_t str_len(const char* s) {
    size_t n = 0;
    while (s[n] != '\0') ++n;
    return n;
}

bool str_eq(const char* a, const char* b) {
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) return false;
        ++i;
    }
    return a[i] == b[i];
}

bool str_starts_with(const char* s, const char* prefix) {
    size_t i = 0;
    while (prefix[i] != '\0') {
        if (s[i] != prefix[i]) return false;
        ++i;
    }
    return true;
}

void print_u64(uint64_t val) {
    char buf[24];
    int idx = 0;
    if (val == 0) {
        BriansKernel::console_putchar('0');
        return;
    }
    while (val > 0 && idx < 23) {
        buf[idx++] = static_cast<char>('0' + (val % 10));
        val /= 10;
    }
    while (idx > 0) {
        BriansKernel::console_putchar(buf[--idx]);
    }
}

void draw_cursor(bool visible) {
    if (!g_fb.available || g_startMenuOpen || BriansKernel::explorer_is_open()) return;
    uint32_t px = TERM_X + static_cast<uint32_t>(g_cursorCol) * 8;
    uint32_t py = TERM_Y + static_cast<uint32_t>(g_cursorRow) * 16 + 13;
    BriansKernel::fb_fill_rect(g_fb, px, py, 8, 2, visible ? 0xFF38B6FF : BG_COLOR);
}

void print_prompt() {
    char pathBuf[128];
    BriansKernel::ramfs_get_cwd_path(pathBuf, sizeof(pathBuf));
    BriansKernel::console_print(pathBuf);
    BriansKernel::console_print("> ");
    g_promptLen = str_len(pathBuf) + 2;
}

void handle_echo_command(const char* args) {
    int redirectIdx = -1;
    for (int i = 0; args[i] != '\0'; ++i) {
        if (args[i] == '>') {
            redirectIdx = i;
            break;
        }
    }

    if (redirectIdx < 0) {
        BriansKernel::console_print(args);
        BriansKernel::console_putchar('\n');
        return;
    }

    char textBuf[128];
    int tLen = redirectIdx;
    while (tLen > 0 && args[tLen - 1] == ' ') --tLen;
    for (int i = 0; i < tLen && i < 126; ++i) textBuf[i] = args[i];
    textBuf[tLen] = '\n';
    textBuf[tLen + 1] = '\0';

    const char* fileName = args + redirectIdx + 1;
    while (*fileName == ' ') ++fileName;
    if (*fileName == '\0') {
        BriansKernel::console_print("Syntax error: missing target filename.\n");
        return;
    }

    if (BriansKernel::ramfs_write_file(BriansKernel::ramfs_cwd(), fileName, textBuf, static_cast<size_t>(tLen + 1))) {
        BriansKernel::console_print("Wrote file: ");
        BriansKernel::console_print(fileName);
        BriansKernel::console_putchar('\n');
    }
}

void run_command_str(const char* cmd) {
    if (str_eq(cmd, "help")) {
        BriansKernel::console_print("Commands: help, ver, sysinfo, meminfo, ps, dir, cd, mkdir, type, echo, run, ring3test, diskinfo, disksave, diskload, explorer, cls, reboot\n");
    } else if (str_eq(cmd, "ver")) {
        BriansKernel::console_print("BriansSoftwareWindows11 Pro [Version 0.1.0-AGPLv3]\n");
    } else if (str_eq(cmd, "sysinfo")) {
        BriansKernel::console_print("Arch: x86_64 Long Mode | CPL=3 SYSCALL/SYSRET | ATA PIO | RAMFS + PE32+\n");
    } else if (str_eq(cmd, "meminfo")) {
        BriansKernel::MemoryStats st = BriansKernel::pmm_get_stats();
        BriansKernel::console_print("RAM Total: ");
        print_u64(st.totalBytes / (1024 * 1024));
        BriansKernel::console_print(" MiB | Free: ");
        print_u64(st.freeBytes / (1024 * 1024));
        BriansKernel::console_print(" MiB | Heap Used: ");
        print_u64(st.heapAllocatedBytes);
        BriansKernel::console_print(" B\n");
    } else if (str_eq(cmd, "ps")) {
        BriansKernel::scheduler_print_tasks();
    } else if (str_eq(cmd, "ring3test")) {
        BriansKernel::usermode_run_ring3_demo();
    } else if (str_eq(cmd, "explorer")) {
        BriansKernel::explorer_open(g_fb);
        BriansKernel::mouse_redraw_cursor();
    } else if (str_eq(cmd, "diskinfo")) {
        BriansKernel::console_print(BriansKernel::ata_is_present()
            ? "[ATA] Primary Master Disk detected (28-bit LBA PIO active).\n"
            : "[ATA] No primary ATA hard disk attached.\n");
    } else if (str_starts_with(cmd, "disksave ")) {
        BriansKernel::VfsNode* f = BriansKernel::ramfs_find_child(BriansKernel::ramfs_cwd(), cmd + 9);
        if (f && !f->isDirectory && f->data &&
            BriansKernel::ata_save_named_file(f->name, f->data, static_cast<uint32_t>(f->size))) {
            BriansKernel::console_print("[ATA] Saved file to persistent virtual disk!\n");
        } else {
            BriansKernel::console_print("[ATA] Failed to save file to disk.\n");
        }
    } else if (str_eq(cmd, "diskload")) {
        char nameBuf[64] = {};
        uint8_t fileBuf[4096] = {};
        uint32_t fileSize = 0;
        if (BriansKernel::ata_load_named_file(nameBuf, sizeof(nameBuf), fileBuf, sizeof(fileBuf), &fileSize)) {
            BriansKernel::ramfs_write_file(BriansKernel::ramfs_cwd(), nameBuf, fileBuf, fileSize);
            BriansKernel::console_print("[ATA] Restored from disk: ");
            BriansKernel::console_print(nameBuf);
            BriansKernel::console_putchar('\n');
        } else {
            BriansKernel::console_print("[ATA] No persistent file found on disk.\n");
        }
    } else if (str_eq(cmd, "dir")) {
        BriansKernel::VfsNode* dir = BriansKernel::ramfs_cwd();
        BriansKernel::VfsNode* child = dir ? dir->firstChild : nullptr;
        while (child) {
            if (child->isDirectory) {
                BriansKernel::console_print("<DIR>   ");
            } else {
                print_u64(child->size);
                BriansKernel::console_print(" B   ");
            }
            BriansKernel::console_print(child->name);
            BriansKernel::console_putchar('\n');
            child = child->nextSibling;
        }
    } else if (str_starts_with(cmd, "cd ")) {
        if (!BriansKernel::ramfs_cd(cmd + 3)) {
            BriansKernel::console_print("The system cannot find the path specified.\n");
        }
    } else if (str_starts_with(cmd, "mkdir ")) {
        if (BriansKernel::ramfs_mkdir(BriansKernel::ramfs_cwd(), cmd + 6)) {
            BriansKernel::console_print("Directory created.\n");
        }
    } else if (str_starts_with(cmd, "type ")) {
        BriansKernel::VfsNode* f = BriansKernel::ramfs_find_child(BriansKernel::ramfs_cwd(), cmd + 5);
        if (f && !f->isDirectory && f->data) {
            BriansKernel::console_print(reinterpret_cast<const char*>(f->data));
        } else {
            BriansKernel::console_print("File not found.\n");
        }
    } else if (str_starts_with(cmd, "echo ")) {
        handle_echo_command(cmd + 5);
    } else if (str_starts_with(cmd, "run ")) {
        BriansKernel::VfsNode* exe = BriansKernel::ramfs_find_child(BriansKernel::ramfs_cwd(), cmd + 4);
        if (exe && !exe->isDirectory && exe->data) {
            BriansKernel::pe_execute_buffer(exe->data, exe->size);
        } else {
            BriansKernel::console_print("Executable not found in current directory.\n");
        }
    } else if (str_eq(cmd, "cls")) {
        BriansKernel::console_clear();
    } else if (str_eq(cmd, "reboot")) {
        outb(0x64, 0xFE);
    } else {
        BriansKernel::console_print("Unknown command: '");
        BriansKernel::console_print(cmd);
        BriansKernel::console_print("'. Type 'help'.\n");
    }
}

void render_start_menu_popup() {
    if (!g_fb.available) return;
    uint32_t menuW = 360;
    uint32_t menuH = 300;
    uint32_t menuX = (g_fb.width - menuW) / 2;
    uint32_t menuY = g_fb.height - 48 - menuH - 10;

    BriansKernel::fb_fill_rect(g_fb, menuX - 2, menuY - 2, menuW + 4, menuH + 4, 0xFF38B6FF);
    BriansKernel::fb_fill_rect(g_fb, menuX, menuY, menuW, menuH, 0xFF141E30);

    BriansKernel::fb_draw_string(g_fb, menuX + 18, menuY + 16, "BriansSoftwareWindows11 Start", 0xFFF8FAFC, 0xFF141E30);
    BriansKernel::fb_fill_rect(g_fb, menuX + 16, menuY + 38, menuW - 32, 2, 0xFF334155);

    BriansKernel::fb_fill_rect(g_fb, menuX + 20, menuY + 54, 150, 48, 0xFF1E293B);
    BriansKernel::fb_draw_string(g_fb, menuX + 32, menuY + 70, "Run hello.exe", 0xFF38B6FF, 0xFF1E293B);

    BriansKernel::fb_fill_rect(g_fb, menuX + 188, menuY + 54, 150, 48, 0xFF1E293B);
    BriansKernel::fb_draw_string(g_fb, menuX + 200, menuY + 70, "Ring-3 Test", 0xFF2EC4B6, 0xFF1E293B);

    BriansKernel::fb_fill_rect(g_fb, menuX + 20, menuY + 114, 150, 48, 0xFF1E293B);
    BriansKernel::fb_draw_string(g_fb, menuX + 32, menuY + 130, "File Explorer", 0xFFFFB703, 0xFF1E293B);

    BriansKernel::fb_fill_rect(g_fb, menuX + 188, menuY + 114, 150, 48, 0xFF3F1D2E);
    BriansKernel::fb_draw_string(g_fb, menuX + 200, menuY + 130, "Reboot", 0xFFFCA5A5, 0xFF3F1D2E);

    BriansKernel::fb_fill_rect(g_fb, menuX + 16, menuY + menuH - 44, menuW - 32, 1, 0xFF334155);
    BriansKernel::fb_draw_string(g_fb, menuX + 18, menuY + menuH - 30, "Admin | GNU AGPL-3.0-or-later", 0xFF94A3B8, 0xFF141E30);
}

void execute_command() {
    g_cmdBuf[g_cmdLen] = '\0';
    BriansKernel::console_putchar('\n');
    if (g_cmdLen > 0) {
        run_command_str(g_cmdBuf);
    }
    g_cmdLen = 0;
    if (!BriansKernel::explorer_is_open()) {
        print_prompt();
    }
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
    if (explorer_is_open()) return;
    draw_cursor(false);

    if (c == '\n') {
        g_cursorCol = 0;
        ++g_cursorRow;
        if (g_cursorRow >= TERM_ROWS) {
            console_clear();
        }
    } else if (c == '\b') {
        if (g_cursorCol > g_promptLen) {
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

void desktop_tick_timer() {
    ++g_ticks;
    scheduler_on_timer_tick();
    if (!g_fb.available || (g_ticks % 100) != 0) return;

    uint64_t totalSec = g_ticks / 100;
    uint64_t mins = (totalSec / 60) % 60;
    uint64_t secs = totalSec % 60;

    char clockStr[16] = "Up 00:00";
    clockStr[3] = static_cast<char>('0' + (mins / 10));
    clockStr[4] = static_cast<char>('0' + (mins % 10));
    clockStr[6] = static_cast<char>('0' + (secs / 10));
    clockStr[7] = static_cast<char>('0' + (secs % 10));

    uint32_t tbY = g_fb.height - 48;
    fb_draw_string(g_fb, g_fb.width - 230, tbY + 16, clockStr, 0xFF38B6FF, 0xFF0D1321);
}

void desktop_handle_click(uint32_t x, uint32_t y) {
    if (!g_fb.available) return;

    uint32_t tbY = g_fb.height - 48;
    uint32_t startX = (g_fb.width / 2) - 80;

    // Gold File Explorer taskbar icon (startX + 38 .. startX + 60)
    if (y >= tbY && x >= startX + 34 && x <= startX + 64) {
        g_startMenuOpen = false;
        if (explorer_is_open()) {
            explorer_close(g_fb);
        } else {
            explorer_open(g_fb);
        }
        mouse_redraw_cursor();
        return;
    }

    // Start button on taskbar
    if (y >= tbY && x >= startX - 8 && x <= startX + 30) {
        g_startMenuOpen = !g_startMenuOpen;
        if (g_startMenuOpen) {
            render_start_menu_popup();
        } else {
            fb_draw_desktop_scene(g_fb);
            console_clear();
            print_prompt();
        }
        mouse_redraw_cursor();
        return;
    }

    if (g_startMenuOpen) {
        uint32_t menuW = 360;
        uint32_t menuH = 300;
        uint32_t menuX = (g_fb.width - menuW) / 2;
        uint32_t menuY = tbY - menuH - 10;

        bool runHello    = (x >= menuX + 20  && x <= menuX + 170 && y >= menuY + 54 && y <= menuY + 102);
        bool runRing3    = (x >= menuX + 188 && x <= menuX + 338 && y >= menuY + 54 && y <= menuY + 102);
        bool openExp     = (x >= menuX + 20  && x <= menuX + 170 && y >= menuY + 114 && y <= menuY + 162);
        bool runReboot   = (x >= menuX + 188 && x <= menuX + 338 && y >= menuY + 114 && y <= menuY + 162);

        g_startMenuOpen = false;
        if (openExp) {
            explorer_open(g_fb);
            mouse_redraw_cursor();
            return;
        }

        fb_draw_desktop_scene(g_fb);
        console_clear();
        if (runReboot) {
            run_command_str("reboot");
        } else if (runHello) {
            run_command_str("run hello.exe");
        } else if (runRing3) {
            run_command_str("ring3test");
        }
        print_prompt();
        mouse_redraw_cursor();
        return;
    }

    if (explorer_handle_click(g_fb, x, y)) {
        mouse_redraw_cursor();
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
    console_print("[OK] Ring-3 User Mode (SYSCALL/SYSRET) & TSS Active\n");
    console_print("[OK] ATA PIO Primary Master Disk & RAMFS Mounted at C:\\\n");
    console_print("[OK] Type 'ring3test', 'disksave README.txt', 'explorer', or click gold icon.\n\n");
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

    if (explorer_is_open()) return;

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
