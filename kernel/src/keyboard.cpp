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
#include "fat32.hpp"
#include "net.hpp"
#include "compositor.hpp"
#include <stddef.h>

namespace {

BriansKernel::FramebufferInfo g_fb{};

constexpr size_t   TERM_COLS = 78;
constexpr size_t   TERM_ROWS = 22;
constexpr uint32_t FG_COLOR = 0xFFE2E8F0;
constexpr uint32_t BG_COLOR = 0xFF0F172A;

char   g_textGrid[TERM_ROWS][TERM_COLS];
size_t g_cursorRow = 0;
size_t g_cursorCol = 0;
size_t g_promptLen = 5;
bool   g_shiftDown = false;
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
    if (!g_fb.available || !BriansKernel::compositor_is_terminal_visible()) return;
    uint32_t tx, ty, tw, th;
    BriansKernel::compositor_get_terminal_rect(tx, ty, tw, th);
    uint32_t px = tx + static_cast<uint32_t>(g_cursorCol) * 8;
    uint32_t py = ty + static_cast<uint32_t>(g_cursorRow) * 16 + 13;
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
    if (*fileName == '\0') return;

    if (BriansKernel::ramfs_write_file(BriansKernel::ramfs_cwd(), fileName, textBuf, static_cast<size_t>(tLen + 1))) {
        BriansKernel::console_print("Wrote RAMFS file: ");
        BriansKernel::console_print(fileName);
        BriansKernel::console_putchar('\n');
        BriansKernel::compositor_render_all();
    }
}

void run_command_str(const char* cmd) {
    char clean[128];
    size_t len = 0;
    while (cmd[len] != '\0' && len < 127) {
        clean[len] = cmd[len];
        ++len;
    }
    while (len > 0 && clean[len - 1] == ' ') --len;
    clean[len] = '\0';

    if (str_eq(clean, "help")) {
        BriansKernel::console_print("Commands: help, ver, sysinfo, meminfo, ps, netinfo, dhcp, ping, nslookup, curl, dir, cd, mkdir, type, echo, run, fat32dir, fat32save, fat32read, fat32run, fat32start, start, cls, reboot\n");
    } else if (str_eq(clean, "ver")) {
        BriansKernel::console_print("BriansSoftwareWindows11 Pro [Version 0.1.0-AGPLv3]\n");
    } else if (str_eq(clean, "sysinfo")) {
        BriansKernel::console_print("x86_64 Long Mode | Isolated CR3 Ring-3 PE32+ | FAT32 | Intel E1000 NIC\n");
    } else if (str_eq(clean, "meminfo")) {
        BriansKernel::MemoryStats st = BriansKernel::pmm_get_stats();
        BriansKernel::console_print("RAM Total: ");
        print_u64(st.totalBytes / (1024 * 1024));
        BriansKernel::console_print(" MiB | Free: ");
        print_u64(st.freeBytes / (1024 * 1024));
        BriansKernel::console_print(" MiB | Heap: ");
        print_u64(st.heapAllocatedBytes);
        BriansKernel::console_print(" B\n");
    } else if (str_eq(clean, "ps")) {
        BriansKernel::scheduler_print_tasks();
    } else if (str_eq(clean, "netinfo")) {
        BriansKernel::net_print_info();
    } else if (str_eq(clean, "dhcp")) {
        BriansKernel::net_dhcp_discover();
    } else if (str_eq(clean, "ping")) {
        BriansKernel::net_ping_target("10.0.2.2");
    } else if (str_starts_with(clean, "ping ")) {
        BriansKernel::net_ping_target(clean + 5);
    } else if (str_starts_with(clean, "nslookup ")) {
        uint8_t resolved[4] = {};
        BriansKernel::net_dns_lookup(clean + 9, resolved);
    } else if (str_starts_with(clean, "curl ")) {
        BriansKernel::net_http_get(clean + 5);
    } else if (str_eq(clean, "fat32dir")) {
        BriansKernel::fat32_list_root();
    } else if (str_starts_with(clean, "fat32save ")) {
        BriansKernel::VfsNode* f = BriansKernel::ramfs_find_child(BriansKernel::ramfs_cwd(), clean + 10);
        if (f && !f->isDirectory && f->data &&
            BriansKernel::fat32_write_file_83(f->name, f->data, static_cast<uint32_t>(f->size))) {
            BriansKernel::console_print("[FAT32] Saved file to persistent disk.img!\n");
        } else {
            BriansKernel::console_print("[FAT32] Write failed.\n");
        }
    } else if (str_starts_with(clean, "fat32read ")) {
        uint8_t buf[2052] = {};
        uint32_t sz = 0;
        if (BriansKernel::fat32_read_file_83(clean + 10, buf, 2048, &sz)) {
            buf[sz] = '\0';
            BriansKernel::console_print(reinterpret_cast<const char*>(buf));
        } else {
            BriansKernel::console_print("[FAT32] File not found on disk.img.\n");
        }
    } else if (str_starts_with(clean, "fat32run ")) {
        BriansKernel::fat32_exec_file_83(clean + 9);
    } else if (str_eq(clean, "dir")) {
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
    } else if (str_starts_with(clean, "cd ")) {
        if (BriansKernel::ramfs_cd(clean + 3)) {
            BriansKernel::compositor_render_all();
        } else {
            BriansKernel::console_print("Path not found.\n");
        }
    } else if (str_starts_with(clean, "mkdir ")) {
        if (BriansKernel::ramfs_mkdir(BriansKernel::ramfs_cwd(), clean + 6)) {
            BriansKernel::console_print("Directory created.\n");
            BriansKernel::compositor_render_all();
        }
    } else if (str_starts_with(clean, "type ")) {
        BriansKernel::VfsNode* f = BriansKernel::ramfs_find_child(BriansKernel::ramfs_cwd(), clean + 5);
        if (f && !f->isDirectory && f->data) {
            BriansKernel::console_print(reinterpret_cast<const char*>(f->data));
        } else {
            BriansKernel::console_print("File not found.\n");
        }
    } else if (str_starts_with(clean, "echo ")) {
        handle_echo_command(clean + 5);
    } else if (str_starts_with(clean, "run ")) {
        BriansKernel::VfsNode* exe = BriansKernel::ramfs_find_child(BriansKernel::ramfs_cwd(), clean + 4);
        if (exe && !exe->isDirectory && exe->data) {
            BriansKernel::pe_execute_buffer(exe->data, exe->size);
        } else {
            BriansKernel::console_print("Executable not found.\n");
        }
    } else if (str_starts_with(clean, "start ")) {
        BriansKernel::VfsNode* exe = BriansKernel::ramfs_find_child(BriansKernel::ramfs_cwd(), clean + 6);
        if (exe && !exe->isDirectory && exe->data) {
            uint32_t pid = BriansKernel::pe_spawn_background(exe->name, exe->data, exe->size);
            if (pid) {
                BriansKernel::console_print("[SPAWN] Launched Ring-3 PID ");
                print_u64(pid);
                BriansKernel::console_print(" in background CR3!\n");
            }
        } else {
            BriansKernel::console_print("Executable not found.\n");
        }
    } else if (str_starts_with(clean, "fat32start ")) {
        auto* buf = static_cast<uint8_t*>(BriansKernel::kmalloc(32768));
        uint32_t sz = 0;
        if (buf && BriansKernel::fat32_read_file_83(clean + 11, buf, 32768, &sz)) {
            uint32_t pid = BriansKernel::pe_spawn_background(clean + 11, buf, sz);
            BriansKernel::kfree(buf);
            if (pid) {
                BriansKernel::console_print("[SPAWN] Launched FAT32 Ring-3 PID ");
                print_u64(pid);
                BriansKernel::console_print(" in background CR3!\n");
            }
        } else {
            if (buf) BriansKernel::kfree(buf);
            BriansKernel::console_print("[FAT32] Executable not found.\n");
        }
    } else if (str_eq(clean, "cls")) {
        BriansKernel::console_clear();
    } else if (str_eq(clean, "reboot")) {
        outb(0x64, 0xFE);
    } else {
        BriansKernel::console_print("Unknown command: '");
        BriansKernel::console_print(clean);
        BriansKernel::console_print("'.\n");
    }
}

void execute_command() {
    g_cmdBuf[g_cmdLen] = '\0';
    BriansKernel::console_putchar('\n');
    // Acknowledge IRQ1 to PIC before running commands so IRQ0 PIT timer ticks during syscalls
    outb(0x20, 0x20);
    if (g_cmdLen > 0) {
        run_command_str(g_cmdBuf);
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

void console_redraw_buffer() {
    if (!g_fb.available || !compositor_is_terminal_visible()) return;
    uint32_t tx, ty, tw, th;
    compositor_get_terminal_rect(tx, ty, tw, th);
    for (size_t r = 0; r < TERM_ROWS; ++r) {
        for (size_t c = 0; c < TERM_COLS; ++c) {
            char ch = g_textGrid[r][c];
            if (ch >= ' ' && ch <= '~') {
                fb_draw_char(g_fb, tx + static_cast<uint32_t>(c) * 8,
                             ty + static_cast<uint32_t>(r) * 16, ch, FG_COLOR, BG_COLOR);
            }
        }
    }
    draw_cursor(true);
}

void console_scroll_up() {
    for (size_t r = 1; r < TERM_ROWS; ++r) {
        for (size_t c = 0; c < TERM_COLS; ++c) {
            g_textGrid[r - 1][c] = g_textGrid[r][c];
        }
    }
    for (size_t c = 0; c < TERM_COLS; ++c) {
        g_textGrid[TERM_ROWS - 1][c] = ' ';
    }
    g_cursorRow = TERM_ROWS - 1;
    if (g_fb.available && BriansKernel::compositor_is_terminal_visible()) {
        uint32_t tx, ty, tw, th;
        BriansKernel::compositor_get_terminal_rect(tx, ty, tw, th);
        BriansKernel::fb_fill_rect(g_fb, tx - 4, ty - 2, tw, th, BG_COLOR);
        BriansKernel::console_redraw_buffer();
    }
}

void console_clear() {
    for (size_t r = 0; r < TERM_ROWS; ++r) {
        for (size_t c = 0; c < TERM_COLS; ++c) {
            g_textGrid[r][c] = ' ';
        }
    }
    if (g_fb.available && compositor_is_terminal_visible()) {
        uint32_t tx, ty, tw, th;
        compositor_get_terminal_rect(tx, ty, tw, th);
        fb_fill_rect(g_fb, tx - 4, ty - 2, tw, th, BG_COLOR);
    }
    g_cursorRow = 0;
    g_cursorCol = 0;
    draw_cursor(true);
}

void console_putchar(char c) {
    draw_cursor(false);

    uint32_t tx = 0, ty = 0, tw = 0, th = 0;
    bool vis = g_fb.available && compositor_is_terminal_visible();
    if (vis) compositor_get_terminal_rect(tx, ty, tw, th);

    if (c == '\n') {
        g_cursorCol = 0;
        ++g_cursorRow;
        if (g_cursorRow >= TERM_ROWS) console_scroll_up();
    } else if (c == '\b') {
        if (g_cursorCol > g_promptLen) {
            --g_cursorCol;
            g_textGrid[g_cursorRow][g_cursorCol] = ' ';
            if (vis) {
                fb_draw_char(g_fb, tx + static_cast<uint32_t>(g_cursorCol) * 8,
                             ty + static_cast<uint32_t>(g_cursorRow) * 16, ' ', FG_COLOR, BG_COLOR);
            }
        }
    } else {
        g_textGrid[g_cursorRow][g_cursorCol] = c;
        if (vis) {
            fb_draw_char(g_fb, tx + static_cast<uint32_t>(g_cursorCol) * 8,
                         ty + static_cast<uint32_t>(g_cursorRow) * 16, c, FG_COLOR, BG_COLOR);
        }
        ++g_cursorCol;
        if (g_cursorCol >= TERM_COLS) {
            g_cursorCol = 0;
            ++g_cursorRow;
            if (g_cursorRow >= TERM_ROWS) console_scroll_up();
        }
    }

    draw_cursor(true);
}

void console_print(const char* str) {
    for (size_t i = 0; str[i] != '\0'; ++i) {
        console_putchar(str[i]);
    }
}

extern "C" volatile uint64_t g_kernel_tick_counter;

void desktop_tick_timer() {
    ++g_ticks;
    g_kernel_tick_counter = g_ticks;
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
    compositor_on_mouse_down(x, y);
}

void keyboard_init(const FramebufferInfo& fb) {
    g_fb = fb;
    while (inb(0x64) & 0x01) {
        (void)inb(0x60);
    }
    console_clear();
    console_print("BriansSoftwareWindows11 Pro [Kernel v0.1.0 - x86_64 Long Mode]\n");
    console_print("(c) 2026 Brian Croner / Brians Software (GNU AGPL-3.0-or-later)\n\n");
    console_print("[OK] Isolated CR3 Ring-3 PE32+ & Multi-Cluster FAT32 ('fat32run')\n");
    if (net_is_ready()) {
        console_print("[OK] Intel E1000 NIC Online (Type 'netinfo', 'dhcp', or 'ping')\n");
    }
    console_print("[OK] Multi-Window Compositor Active\n\n");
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
