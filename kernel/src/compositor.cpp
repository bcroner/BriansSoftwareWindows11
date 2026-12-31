// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "compositor.hpp"
#include "keyboard.hpp"
#include "kutil.hpp"
#include "mouse.hpp"
#include "pe_exec.hpp"
#include "pmm.hpp"
#include "power.hpp"
#include "rtc.hpp"
#include "scheduler.hpp"
#include "shell.hpp"
#include "terminal.hpp"
#include "vfs.hpp"

using namespace BriansAbi;

namespace {

using namespace BriansKernel;

constexpr int TITLE_H = 34, TASKBAR_H = 48, CURSOR_W = 12, CURSOR_H = 18;
constexpr int MAX_WINDOWS = 16, MSG_QUEUE = 64;

constexpr uint32_t C_BLUE = 0xFF38B6FF, C_AMBER = 0xFFFFB703, C_TEAL = 0xFF2EC4B6, C_VIOLET = 0xFFA78BFA;
constexpr uint32_t C_BODY = 0xFF0F172A, C_TITLE = 0xFF141E30, C_TILE = 0xFF1E293B, C_LINE = 0xFF334155;
constexpr uint32_t C_TEXT = 0xFFF8FAFC, C_MUTED = 0xFF94A3B8, C_RED = 0xFFE63946, C_BAR = 0xFF0D1321;

// Win32 message numbers
enum : uint32_t {
    WM_MOVE = 0x03, WM_ACTIVATE = 0x06, WM_PAINT = 0x0F, WM_CLOSE = 0x10, WM_KEYDOWN = 0x100, WM_KEYUP = 0x101,
    WM_CHAR = 0x102, WM_MOUSEMOVE = 0x200, WM_LBUTTONDOWN = 0x201, WM_LBUTTONUP = 0x202, WM_RBUTTONDOWN = 0x204,
    WM_RBUTTONUP = 0x205, WM_MOUSEWHEEL = 0x20A
};

enum class Kind : uint8_t { None, Terminal, Explorer, Program };

struct Window {
    Kind      kind;
    bool      visible, minimized, needsPaint, closeAsked;
    uint32_t  hwnd, pid, accent;
    char      title[64];
    int       x, y, w, h; // position of the frame, size of the client area
    uint32_t* surface;    // programs only
    WinMsg    queue[MSG_QUEUE];
    uint32_t  head, tail;

    Rect frame() const  { return { x - 2, y - 2, w + 4, h + TITLE_H + 4 }; }
    Rect client() const { return { x, y + TITLE_H, w, h }; }
    bool shown() const  { return kind != Kind::None && visible && !minimized; }
};

FramebufferInfo g_fb{};
Canvas   g_back{};
Window   g_wins[MAX_WINDOWS];
int      g_order[MAX_WINDOWS]; // bottom to top
int      g_orderCount = 0;
uint32_t g_nextHwnd = 0x100;
uint32_t g_desktopPid = 0;
Rect     g_dirty{};

int  g_mouseX = 0, g_mouseY = 0;
bool g_left = false, g_right = false;
int  g_drag = -1, g_dragDX = 0, g_dragDY = 0;
int  g_capture = -1; // window that received the button press
bool g_startOpen = false;
uint16_t g_clockMinute = 0xFFFF;

constexpr const char* CURSOR[CURSOR_H] = {
    "X           ", "XX          ", "X.X         ", "X..X        ", "X...X       ", "X....X      ",
    "X.....X     ", "X......X    ", "X.......X   ", "X........X  ", "X.........X ", "X......XXXXX",
    "X...X..X    ", "X..X X..X   ", "X.X  X..X   ", "XX    X..X  ", "X     X..X  ", "       XX   "
};

struct Tile { const char* label; const char* sub; uint32_t color; const char* program; const char* typed; };
constexpr Tile TILES[] = {
    { "Terminal",       "Command line",      C_BLUE,   nullptr,                              nullptr },
    { "File Explorer",  "C: and D:",         C_AMBER,  nullptr,                              nullptr },
    { "Notepad",        "Edit text files",   C_TEAL,   "C:\\Windows\\System32\\notepad.exe", nullptr },
    { "Calculator",     "Quick sums",        C_VIOLET, "C:\\Windows\\System32\\calc.exe",    nullptr },
    { "System Monitor", "Memory and uptime", C_BLUE,   "C:\\Windows\\System32\\guiapp.exe",  nullptr },
    { "Network Check",  "DHCP, then ping",   C_TEAL,   nullptr,                              "dhcp\nping\n" },
};
constexpr int TILE_COUNT = sizeof(TILES) / sizeof(TILES[0]);
constexpr int MENU_W = 380, MENU_H = 324;

// ---- File Explorer state ---------------------------------------------------

constexpr int EXP_ROW_H = 24, EXP_TOP = 40, EXP_MAX = 256;
char      g_expPath[VFS_MAX_PATH] = "C:\\";
struct ExpItem { char name[60]; uint64_t size; bool dir; };
ExpItem   g_expItems[EXP_MAX];
int       g_expCount = 0, g_expScroll = 0, g_expSelected = -1;
uint32_t  g_expGeneration = 0;

void explorer_reload() {
    g_expGeneration = vfs_generation();
    g_expCount = 0;
    static DirEntry e;
    while (g_expCount < EXP_MAX && vfs_list(g_expPath, static_cast<size_t>(g_expCount), e) == ST_OK) {
        ExpItem& it = g_expItems[g_expCount++];
        str_copy(it.name, e.name, sizeof(it.name));
        it.size = e.size;
        it.dir = e.isDirectory;
    }
    if (g_expSelected >= g_expCount) g_expSelected = -1;
}

int explorer_rows(const Window& w) { return (w.h - EXP_TOP - 8) / EXP_ROW_H; }

void explorer_scroll(const Window& w, int by) {
    int max = g_expCount - explorer_rows(w);
    g_expScroll += by;
    if (g_expScroll > max) g_expScroll = max;
    if (g_expScroll < 0) g_expScroll = 0;
}

void explorer_go(const char* path) {
    char next[VFS_MAX_PATH];
    DirEntry e;
    if (vfs_normalize(g_expPath, path, next) || vfs_stat(next, e) || !e.isDirectory) return;
    str_copy(g_expPath, next, sizeof(g_expPath));
    g_expScroll = 0;
    g_expSelected = -1;
    explorer_reload();
}

void explorer_open_item(int i) {
    if (i < 0 || i >= g_expCount) return;
    if (g_expItems[i].dir) { explorer_go(g_expItems[i].name); return; }
    char full[VFS_MAX_PATH];
    if (vfs_normalize(g_expPath, g_expItems[i].name, full)) return;
    char cmd[VFS_MAX_PATH + 48];
    if (str_iends(full, ".exe")) {
        cmd[0] = '\0';
    } else if (str_iends(full, ".txt") || str_iends(full, ".md") || str_iends(full, ".log") || str_iends(full, ".ini")) {
        str_copy(cmd, "C:\\Windows\\System32\\notepad.exe ", sizeof(cmd));
    } else {
        return; // no program is associated with this type
    }
    str_cat(cmd, "\"", sizeof(cmd));
    str_cat(cmd, full, sizeof(cmd));
    str_cat(cmd, "\"", sizeof(cmd));
    process_spawn(cmd, g_expPath, true);
}

// ---- Windows ------------------------------------------------------------------

void dirty(Rect r) { g_dirty = g_dirty.unite(r); }
void dirty_all() { dirty({ 0, 0, g_back.w, g_back.h }); }
Rect taskbar_rect() { return { 0, g_back.h - TASKBAR_H, g_back.w, TASKBAR_H }; }
Rect menu_rect() { return { (g_back.w - MENU_W) / 2, g_back.h - TASKBAR_H - MENU_H - 10, MENU_W, MENU_H }; }
Rect tile_rect(int i) {
    Rect m = menu_rect();
    return { m.x + 14 + (i % 2) * 180, m.y + 48 + (i / 2) * 68, 172, 60 };
}
Rect power_rect(int i) { // 0 restart, 1 shut down
    Rect m = menu_rect();
    return { m.x + 14 + i * 180, m.y + m.h - 60, 172, 44 };
}

int focused() {
    for (int i = g_orderCount - 1; i >= 0; --i) if (g_wins[g_order[i]].shown()) return g_order[i];
    return -1;
}

void post(Window& w, uint32_t msg, uint64_t wp, int64_t lp) {
    if (w.kind != Kind::Program) return;
    if (msg == WM_MOUSEMOVE && w.head != w.tail) { // keep only the latest position
        WinMsg& last = w.queue[(w.head + MSG_QUEUE - 1) % MSG_QUEUE];
        if (last.message == WM_MOUSEMOVE) { last.lParam = lp; last.wParam = wp; return; }
    }
    uint32_t next = (w.head + 1) % MSG_QUEUE;
    if (next == w.tail) return;
    w.queue[w.head] = { w.hwnd, msg, wp, lp, scheduler_ticks(), g_mouseX, g_mouseY };
    w.head = next;
    scheduler_wake(w.pid);
}

void focus_changed(int before) {
    int now = focused();
    if (now == before) return;
    if (before >= 0 && g_wins[before].kind == Kind::Program) post(g_wins[before], WM_ACTIVATE, 0, 0);
    if (now >= 0) post(g_wins[now], WM_ACTIVATE, 1, 0);
    if (before >= 0) dirty(g_wins[before].frame());
    if (now >= 0) dirty(g_wins[now].frame());
    dirty(taskbar_rect());
}

void bring_to_front(int idx) {
    int before = focused();
    int at = 0;
    while (at < g_orderCount && g_order[at] != idx) ++at;
    if (at == g_orderCount) return;
    for (; at + 1 < g_orderCount; ++at) g_order[at] = g_order[at + 1];
    g_order[at] = idx;
    dirty(g_wins[idx].frame());
    focus_changed(before);
}

void set_minimized(int idx, bool on) {
    int before = focused();
    g_wins[idx].minimized = on;
    dirty(g_wins[idx].frame());
    dirty(taskbar_rect());
    focus_changed(before);
    if (!on) bring_to_front(idx);
}

int new_window(Kind kind, const char* title, uint32_t accent, int x, int y, int w, int h) {
    for (int i = 0; i < MAX_WINDOWS; ++i) {
        Window& win = g_wins[i];
        if (win.kind != Kind::None) continue;
        memset(&win, 0, sizeof(win));
        win.kind = kind;
        win.visible = true;
        win.hwnd = g_nextHwnd++;
        win.accent = accent;
        str_copy(win.title, title, sizeof(win.title));
        win.x = x; win.y = y; win.w = w; win.h = h;
        g_order[g_orderCount++] = i;
        return i;
    }
    return -1;
}

void remove_window(int idx) {
    int before = focused();
    Window& w = g_wins[idx];
    dirty(w.frame());
    dirty(taskbar_rect());
    kfree(w.surface);
    w.surface = nullptr;
    w.kind = Kind::None;
    int out = 0;
    for (int i = 0; i < g_orderCount; ++i) if (g_order[i] != idx) g_order[out++] = g_order[i];
    g_orderCount = out;
    if (g_drag == idx) g_drag = -1;
    if (g_capture == idx) g_capture = -1;
    if (before == idx) before = -1;
    focus_changed(before);
}

int find_kind(Kind k) {
    for (int i = 0; i < MAX_WINDOWS; ++i) if (g_wins[i].kind == k) return i;
    return -1;
}

void open_builtin(Kind k) {
    int i = find_kind(k);
    if (i < 0) {
        i = k == Kind::Terminal
            ? new_window(k, "BriansOS Terminal (AGPLv3)", C_BLUE, 70, 60, TERM_COLS * 8 + 24, TERM_ROWS * 16 + 16)
            : new_window(k, "File Explorer", C_AMBER, 540, 150, 660, 392);
        if (i < 0) return;
        if (k == Kind::Explorer) explorer_reload();
    }
    set_minimized(i, false);
}

void close_window(int idx) {
    Window& w = g_wins[idx];
    if (w.kind != Kind::Program) { remove_window(idx); return; }
    if (w.closeAsked && w.head != w.tail) { // it never read the first request: it is stuck
        task_kill(w.pid);
        return;
    }
    w.closeAsked = true;
    post(w, WM_CLOSE, 0, 0);
}

Window* owned(uint32_t pid, uint32_t hwnd) {
    for (Window& w : g_wins) if (w.kind == Kind::Program && w.hwnd == hwnd && w.pid == pid) return &w;
    return nullptr;
}

// ---- Drawing ----------------------------------------------------------------

void format_size(uint64_t bytes, char out[24]) {
    bool kb = bytes >= 1024;
    fmt_u64(out, kb ? (bytes + 1023) / 1024 : bytes);
    str_cat(out, kb ? " KB" : " B", 24);
}

void draw_explorer(const Window& w) {
    Rect c = w.client();
    auto button = [&](int x, int width, const char* label, uint32_t color) {
        g_back.fill({ c.x + x, c.y + 8, width, 24 }, C_TILE);
        g_back.text(c.x + x + 10, c.y + 12, label, color);
    };
    button(12, 44, "Up", C_BLUE);
    button(62, 36, "C:", C_AMBER);
    button(104, 36, "D:", C_AMBER);
    g_back.text(c.x + 152, c.y + 12, g_expPath, C_TEXT);

    int rows = explorer_rows(w);
    for (int r = 0; r < rows && r + g_expScroll < g_expCount; ++r) {
        const ExpItem& it = g_expItems[r + g_expScroll];
        Rect row{ c.x + 12, c.y + EXP_TOP + r * EXP_ROW_H, w.w - 24, EXP_ROW_H - 2 };
        bool sel = r + g_expScroll == g_expSelected;
        g_back.fill(row, sel ? 0xFF1D4ED8 : (r & 1) ? 0xFF162033 : 0xFF111927);
        g_back.text(row.x + 8, row.y + 3, it.dir ? "[DIR] " : "[FILE]", it.dir ? C_AMBER : C_TEAL);
        g_back.text(row.x + 64, row.y + 3, it.name, C_TEXT);
        if (!it.dir) {
            char size[24];
            format_size(it.size, size);
            g_back.text(row.x + row.w - 8 - static_cast<int>(str_len(size)) * 8, row.y + 3, size, C_MUTED);
        }
    }
    if (g_expCount == 0) {
        g_back.text(c.x + 20, c.y + EXP_TOP + 6, g_expPath[0] == 'D' && g_expPath[3] == '\0'
            ? "Drive D: is empty or not available." : "This folder is empty.", C_MUTED);
    }
}

void draw_window(int idx, bool isFocused) {
    Window& w = g_wins[idx];
    if (w.frame().intersect(g_back.clip).empty()) return;
    Rect saved = g_back.clip;
    g_back.frame(w.frame(), isFocused ? w.accent : C_LINE);
    Rect inner{ w.x - 1, w.y - 1, w.w + 2, w.h + TITLE_H + 2 };
    g_back.frame(inner, isFocused ? w.accent : C_LINE);
    g_back.fill({ w.x, w.y, w.w, TITLE_H }, isFocused ? C_TITLE : C_BODY);

    g_back.fill({ w.x + w.w - 58, w.y + 7, 20, 20 }, C_LINE);
    g_back.text(w.x + w.w - 52, w.y + 9, "_", C_TEXT);
    g_back.fill({ w.x + w.w - 30, w.y + 7, 20, 20 }, C_RED);
    g_back.text(w.x + w.w - 24, w.y + 9, "X", C_TEXT);

    g_back.clip = saved.intersect({ w.x, w.y, w.w - 66, TITLE_H });
    g_back.text(w.x + 12, w.y + 9, w.title, isFocused ? C_TEXT : C_MUTED);

    g_back.clip = saved.intersect(w.client());
    if (w.kind == Kind::Program) {
        g_back.blit(w.x, w.y + TITLE_H, w.surface, w.w, w.h);
    } else {
        g_back.fill(w.client(), C_BODY);
        if (w.kind == Kind::Terminal) terminal_render(g_back, w.x + 12, w.y + TITLE_H + 8, isFocused);
        else draw_explorer(w);
    }
    g_back.clip = saved;
}

struct TaskButton { int win; Rect r; };

int task_buttons(TaskButton out[MAX_WINDOWS], Rect& start) {
    int n = 0;
    for (int i = 0; i < MAX_WINDOWS; ++i) if (g_wins[i].kind != Kind::None && g_wins[i].visible) out[n++].win = i;
    int avail = g_back.w - 440;
    int width = n ? (avail - 40) / n : 0;
    if (width > 136) width = 136;
    int x = (g_back.w - (40 + n * width)) / 2;
    int y = g_back.h - TASKBAR_H;
    start = { x - 6, y + 4, 36, 40 };
    for (int i = 0; i < n; ++i) out[i].r = { x + 40 + i * width, y + 8, width - 6, 32 };
    return n;
}

void draw_taskbar() {
    Rect bar = taskbar_rect();
    if (bar.intersect(g_back.clip).empty()) return;
    Rect saved = g_back.clip;
    g_back.fill(bar, C_BAR);
    TaskButton b[MAX_WINDOWS];
    Rect start;
    int n = task_buttons(b, start);
    if (g_startOpen) g_back.fill(start, C_TILE);
    for (int i = 0; i < 4; ++i) g_back.fill({ start.x + 7 + (i & 1) * 12, start.y + 9 + (i >> 1) * 12, 10, 10 }, C_BLUE);

    int top = focused();
    for (int i = 0; i < n; ++i) {
        const Window& w = g_wins[b[i].win];
        g_back.clip = saved.intersect(b[i].r);
        g_back.fill(b[i].r, b[i].win == top ? C_LINE : C_TILE);
        g_back.clip = saved.intersect({ b[i].r.x + 10, b[i].r.y, b[i].r.w - 20, b[i].r.h });
        g_back.text(b[i].r.x + 10, b[i].r.y + 8, w.kind == Kind::Terminal ? "Terminal" : w.title, w.minimized ? C_MUTED : w.accent);
        g_back.clip = saved;
        if (!w.minimized) g_back.fill({ b[i].r.x + 10, b[i].r.y + 29, b[i].r.w - 20, 2 }, w.accent);
    }

    WallClock t = rtc_now();
    char clock[16], date[24], num[8];
    fmt_u64(clock, t.hour, 2, '0');
    str_cat(clock, ":", sizeof(clock));
    fmt_u64(num, t.minute, 2, '0');
    str_cat(clock, num, sizeof(clock));
    fmt_u64(date, t.year, 4, '0');
    str_cat(date, "-", sizeof(date));
    fmt_u64(num, t.month, 2, '0');
    str_cat(date, num, sizeof(date));
    str_cat(date, "-", sizeof(date));
    fmt_u64(num, t.day, 2, '0');
    str_cat(date, num, sizeof(date));
    g_back.text(g_back.w - 60, bar.y + 7, clock, C_TEXT);
    g_back.text(g_back.w - 100, bar.y + 25, date, C_MUTED);
    g_back.text(16, bar.y + 16, "AGPLv3 | x86_64", C_MUTED);
}

void draw_start_menu() {
    Rect m = menu_rect();
    if (!g_startOpen || Rect{ m.x - 2, m.y - 2, m.w + 4, m.h + 4 }.intersect(g_back.clip).empty()) return;
    g_back.fill({ m.x - 2, m.y - 2, m.w + 4, m.h + 4 }, C_BLUE);
    g_back.fill(m, C_TITLE);
    g_back.text(m.x + 16, m.y + 14, "BriansSoftwareWindows11", C_TEXT);
    g_back.fill({ m.x + 14, m.y + 38, m.w - 28, 1 }, C_LINE);
    for (int i = 0; i < TILE_COUNT; ++i) {
        Rect r = tile_rect(i);
        g_back.fill(r, C_TILE);
        g_back.fill({ r.x, r.y, 4, r.h }, TILES[i].color);
        g_back.text(r.x + 16, r.y + 12, TILES[i].label, C_TEXT);
        g_back.text(r.x + 16, r.y + 32, TILES[i].sub, C_MUTED);
    }
    Rect a = power_rect(0), b = power_rect(1);
    g_back.fill(a, C_TILE);
    g_back.text(a.x + 16, a.y + 14, "Restart", C_TEXT);
    g_back.fill(b, 0xFF3F1D2E);
    g_back.text(b.x + 16, b.y + 14, "Shut down", 0xFFFCA5A5);
}

void draw_wallpaper() {
    Rect r = g_back.clip;
    for (int y = r.y; y < r.y + r.h; ++y) {
        uint32_t red = 10 + static_cast<uint32_t>(y * 18 / g_back.h);
        uint32_t green = 36 + static_cast<uint32_t>(y * 54 / g_back.h);
        uint32_t blue = 84 + static_cast<uint32_t>(y * 96 / g_back.h);
        g_back.fill({ r.x, y, r.w, 1 }, 0xFF000000 | (red << 16) | (green << 8) | blue);
    }
}

void draw_cursor() {
    for (int y = 0; y < CURSOR_H; ++y) {
        for (int x = 0; x < CURSOR_W; ++x) {
            char c = CURSOR[y][x];
            if (c != ' ') g_back.fill({ g_mouseX + x, g_mouseY + y, 1, 1 }, c == 'X' ? 0xFF000000 : 0xFFFFFFFF);
        }
    }
}

void compose() {
    Rect r = g_dirty.intersect({ 0, 0, g_back.w, g_back.h });
    g_dirty = {};
    if (!g_fb.available || r.empty()) return;
    g_back.clip = r;
    draw_wallpaper();
    int top = focused();
    for (int i = 0; i < g_orderCount; ++i) {
        if (g_wins[g_order[i]].shown()) draw_window(g_order[i], g_order[i] == top);
    }
    draw_taskbar();
    draw_start_menu();
    draw_cursor();
    fb_present(g_fb, g_back, r);
}

// ---- Input -------------------------------------------------------------------

void set_start_menu(bool open) {
    if (g_startOpen == open) return;
    g_startOpen = open;
    Rect m = menu_rect();
    dirty({ m.x - 2, m.y - 2, m.w + 4, m.h + 4 });
    dirty(taskbar_rect());
}

void activate_tile(int i) {
    set_start_menu(false);
    if (i == 0) open_builtin(Kind::Terminal);
    else if (i == 1) open_builtin(Kind::Explorer);
    else if (TILES[i].program) process_spawn(TILES[i].program, "C:\\Users\\Admin", true);
    else if (shell_is_idle()) {
        open_builtin(Kind::Terminal);
        terminal_type(TILES[i].typed);
    }
}

void click_explorer(Window& w, int cx, int cy) {
    if (cy >= 8 && cy < 32) {
        if (cx >= 12 && cx < 56) explorer_go("..");
        else if (cx >= 62 && cx < 98) explorer_go("C:\\");
        else if (cx >= 104 && cx < 140) explorer_go("D:\\");
    } else if (cy >= EXP_TOP) {
        int i = (cy - EXP_TOP) / EXP_ROW_H + g_expScroll;
        // Folders open on one click; a file must be selected first, so a stray
        // click never starts a program.
        if (i < g_expCount && (g_expItems[i].dir || i == g_expSelected)) explorer_open_item(i);
        else g_expSelected = i < g_expCount ? i : -1;
    }
    dirty(w.frame());
}

int window_at(int x, int y) {
    for (int i = g_orderCount - 1; i >= 0; --i) {
        if (g_wins[g_order[i]].shown() && g_wins[g_order[i]].frame().contains(x, y)) return g_order[i];
    }
    return -1;
}

int64_t client_point(const Window& w) {
    int cx = g_mouseX - w.x, cy = g_mouseY - w.y - TITLE_H;
    return static_cast<int64_t>((static_cast<uint32_t>(cy & 0xFFFF) << 16) | static_cast<uint32_t>(cx & 0xFFFF));
}
uint64_t button_state() { return (g_left ? 1U : 0U) | (g_right ? 2U : 0U); }

void press_left() {
    if (g_startOpen) {
        for (int i = 0; i < TILE_COUNT; ++i) if (tile_rect(i).contains(g_mouseX, g_mouseY)) { activate_tile(i); return; }
        if (power_rect(0).contains(g_mouseX, g_mouseY)) system_reboot();
        if (power_rect(1).contains(g_mouseX, g_mouseY)) system_shutdown();
        if (menu_rect().contains(g_mouseX, g_mouseY)) return;
    }
    if (taskbar_rect().contains(g_mouseX, g_mouseY)) {
        TaskButton b[MAX_WINDOWS];
        Rect start;
        int n = task_buttons(b, start);
        if (start.contains(g_mouseX, g_mouseY)) { set_start_menu(!g_startOpen); return; }
        set_start_menu(false);
        for (int i = 0; i < n; ++i) {
            if (!b[i].r.contains(g_mouseX, g_mouseY)) continue;
            if (b[i].win == focused()) set_minimized(b[i].win, true);
            else set_minimized(b[i].win, false);
            return;
        }
        return;
    }
    set_start_menu(false);

    int idx = window_at(g_mouseX, g_mouseY);
    if (idx < 0) return;
    bring_to_front(idx);
    Window& w = g_wins[idx];
    if (g_mouseY < w.y + TITLE_H) {
        if (Rect{ w.x + w.w - 30, w.y + 7, 20, 20 }.contains(g_mouseX, g_mouseY)) close_window(idx);
        else if (Rect{ w.x + w.w - 58, w.y + 7, 20, 20 }.contains(g_mouseX, g_mouseY)) set_minimized(idx, true);
        else { g_drag = idx; g_dragDX = g_mouseX - w.x; g_dragDY = g_mouseY - w.y; }
        return;
    }
    g_capture = idx;
    if (w.kind == Kind::Explorer) click_explorer(w, g_mouseX - w.x, g_mouseY - w.y - TITLE_H);
    else post(w, WM_LBUTTONDOWN, button_state(), client_point(w));
}

void move_window(Window& w, int x, int y) {
    // The title bar always stays reachable.
    int maxX = g_back.w - 80, minX = 80 - w.w;
    int maxY = g_back.h - TASKBAR_H - TITLE_H;
    x = x < minX ? minX : x > maxX ? maxX : x;
    y = y < 2 ? 2 : y > maxY ? maxY : y;
    if (x == w.x && y == w.y) return;
    dirty(w.frame());
    w.x = x;
    w.y = y;
    dirty(w.frame());
}

void handle_mouse(const MouseEvent& e) {
    Rect old{ g_mouseX, g_mouseY, CURSOR_W, CURSOR_H };
    g_mouseX += e.dx;
    g_mouseY += e.dy;
    if (g_mouseX < 0) g_mouseX = 0;
    if (g_mouseY < 0) g_mouseY = 0;
    if (g_mouseX > g_back.w - 1) g_mouseX = g_back.w - 1;
    if (g_mouseY > g_back.h - 1) g_mouseY = g_back.h - 1;
    bool moved = e.dx || e.dy;
    if (moved) { dirty(old); dirty({ g_mouseX, g_mouseY, CURSOR_W, CURSOR_H }); }

    bool leftWas = g_left, rightWas = g_right;
    g_left = e.left;
    g_right = e.right;
    if (moved && g_drag >= 0) move_window(g_wins[g_drag], g_mouseX - g_dragDX, g_mouseY - g_dragDY);

    if (g_left && !leftWas) press_left();
    int target = g_capture >= 0 ? g_capture : window_at(g_mouseX, g_mouseY);
    bool inClient = target >= 0 && (g_capture >= 0 || g_wins[target].client().contains(g_mouseX, g_mouseY));
    if (moved && inClient && g_drag < 0) post(g_wins[target], WM_MOUSEMOVE, button_state(), client_point(g_wins[target]));
    if (!g_left && leftWas) {
        if (g_drag >= 0) post(g_wins[g_drag], WM_MOVE, 0, 0);
        else if (g_capture >= 0) post(g_wins[g_capture], WM_LBUTTONUP, button_state(), client_point(g_wins[g_capture]));
        g_drag = g_capture = -1;
    }
    if (g_right != rightWas && inClient) {
        if (g_right) bring_to_front(target);
        post(g_wins[target], g_right ? WM_RBUTTONDOWN : WM_RBUTTONUP, button_state(), client_point(g_wins[target]));
    }
    if (e.wheel && target >= 0) {
        Window& w = g_wins[target];
        if (w.kind == Kind::Terminal) terminal_scroll(e.wheel * 3);
        else if (w.kind == Kind::Explorer) { explorer_scroll(w, -e.wheel * 3); dirty(w.frame()); }
        else post(w, WM_MOUSEWHEEL, static_cast<uint64_t>(static_cast<uint16_t>(e.wheel * 120)) << 16, client_point(w));
    }
}

void explorer_key(Window& w, const KeyEvent& e) {
    int rows = explorer_rows(w);
    if (e.vk == VK_DOWN && g_expSelected + 1 < g_expCount) ++g_expSelected;
    else if (e.vk == VK_UP && g_expSelected > 0) --g_expSelected;
    else if (e.vk == VK_NEXT) explorer_scroll(w, rows);
    else if (e.vk == VK_PRIOR) explorer_scroll(w, -rows);
    else if (e.vk == VK_RETURN) explorer_open_item(g_expSelected);
    else if (e.vk == VK_BACK) explorer_go("..");
    if ((e.vk == VK_DOWN || e.vk == VK_UP) && g_expSelected >= 0) {
        if (g_expSelected < g_expScroll) g_expScroll = g_expSelected;
        if (g_expSelected >= g_expScroll + rows) g_expScroll = g_expSelected - rows + 1;
    }
    dirty(w.frame());
}

void handle_key(const KeyEvent& e) {
    int f = focused();
    if (e.down && e.vk == VK_LWIN) { set_start_menu(!g_startOpen); return; }
    if (e.down && e.vk == VK_ESCAPE && g_startOpen) { set_start_menu(false); return; }
    if (e.down && e.alt && e.vk == VK_TAB) { // cycle: bring the bottom-most window forward
        for (int i = 0; i < g_orderCount; ++i) if (g_wins[g_order[i]].shown()) { bring_to_front(g_order[i]); break; }
        return;
    }
    if (f < 0) return;
    if (e.down && e.alt && e.vk == VK_F4) { close_window(f); return; }
    Window& w = g_wins[f];
    if (w.kind == Kind::Terminal) terminal_key(e);
    else if (w.kind == Kind::Explorer) { if (e.down) explorer_key(w, e); }
    else {
        post(w, e.down ? WM_KEYDOWN : WM_KEYUP, e.vk, e.down ? 1 : 0xC0000001LL);
        if (e.ch) post(w, WM_CHAR, static_cast<uint8_t>(e.ch), 1);
    }
}

} // namespace

namespace BriansKernel {

void compositor_init(const FramebufferInfo& fb) {
    g_fb = fb;
    g_back.w = fb.available ? static_cast<int>(fb.width) : 1280;
    g_back.h = fb.available ? static_cast<int>(fb.height) : 720;
    if (fb.available) {
        g_back.pix = static_cast<uint32_t*>(pmm_alloc_pages((static_cast<size_t>(g_back.w) * static_cast<size_t>(g_back.h) * 4 + 4095) / 4096));
        if (!g_back.pix) g_fb.available = false;
    }
    g_mouseX = g_back.w / 2;
    g_mouseY = g_back.h / 2;
    open_builtin(Kind::Explorer);
    open_builtin(Kind::Terminal);
    dirty_all();
}

void compositor_wake() { if (g_desktopPid) scheduler_wake(g_desktopPid); }

void compositor_invalidate_terminal() {
    int i = find_kind(Kind::Terminal);
    if (i >= 0 && g_wins[i].shown()) dirty(g_wins[i].client());
}

void compositor_flush_now() { compose(); }

void desktop_task() {
    g_desktopPid = task_current_pid();
    for (;;) {
        KeyEvent k;
        while (keyboard_poll(k)) handle_key(k);
        MouseEvent m;
        while (mouse_poll(m)) handle_mouse(m);
        for (int c = serial_getc(); c >= 0; c = serial_getc()) terminal_serial_input(static_cast<char>(c));

        int ex = find_kind(Kind::Explorer);
        if (ex >= 0 && g_wins[ex].shown() && g_expGeneration != vfs_generation()) {
            explorer_reload();
            dirty(g_wins[ex].frame());
        }
        if (scheduler_ticks() % TIMER_HZ < 2) {
            WallClock t = rtc_now();
            if (t.minute != g_clockMinute) { g_clockMinute = t.minute; dirty(taskbar_rect()); }
        }
        scheduler_reap_detached();
        compose();
        task_sleep(2); // input interrupts wake the desktop sooner
    }
}

uint32_t compositor_create_window(uint32_t pid, const char* title, int x, int y, int w, int h) {
    if (!g_fb.available || w < 1 || h < 1) return 0;
    if (w < 120) w = 120;
    if (h < 40) h = 40;
    if (w > g_back.w) w = g_back.w;
    if (h > g_back.h - TASKBAR_H - TITLE_H) h = g_back.h - TASKBAR_H - TITLE_H;
    size_t bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4;
    auto* surface = static_cast<uint32_t*>(kmalloc(bytes));
    if (!surface) return 0;
    int before = focused();
    static int cascade = 0;
    if (x < 0 || y < 0 || x > g_back.w - 80 || y > g_back.h - 120) { // CW_USEDEFAULT and off-screen requests
        x = 240 + cascade * 34;
        y = 90 + cascade * 30;
        cascade = (cascade + 1) % 6;
    }
    int i = new_window(Kind::Program, title, C_BLUE, x, y, w, h);
    if (i < 0) { kfree(surface); return 0; }
    memset(surface, 0xFF, bytes);
    g_wins[i].surface = surface;
    g_wins[i].pid = pid;
    g_wins[i].visible = false; // until ShowWindow
    g_wins[i].needsPaint = true;
    focus_changed(before);
    return g_wins[i].hwnd;
}

bool compositor_destroy_window(uint32_t pid, uint32_t hwnd) {
    Window* w = owned(pid, hwnd);
    if (!w) return false;
    remove_window(static_cast<int>(w - g_wins));
    return true;
}

void compositor_close_windows_of(uint32_t pid) {
    for (int i = 0; i < MAX_WINDOWS; ++i) if (g_wins[i].kind == Kind::Program && g_wins[i].pid == pid) remove_window(i);
}

bool compositor_draw(uint32_t pid, uint32_t hwnd, const DrawOp& op) {
    Window* w = owned(pid, hwnd);
    if (!w) return false;
    Canvas cv{ w->surface, w->w, w->h, { 0, 0, w->w, w->h } };
    uint32_t color = op.color | 0xFF000000;
    Rect area{ op.x, op.y, op.w, op.h };
    // Reject extents that could overflow the rectangle arithmetic.
    auto wild = [](int v) { return v < -100000 || v > 100000; };
    if (wild(op.x) || wild(op.y) || wild(op.w) || wild(op.h)) return false;
    switch (op.op) {
        case DRAW_RECT: cv.fill(area, color); break;
        case DRAW_TEXT:
            area.w = static_cast<int>(op.len) * 8;
            area.h = 16;
            if (op.flags & DRAW_OPAQUE) cv.fill(area, op.bg | 0xFF000000);
            cv.text(op.x, op.y, static_cast<const char*>(op.data), op.len, color);
            break;
        case DRAW_LINE:
            cv.line(op.x, op.y, op.w, op.h, color);
            area = { op.x < op.w ? op.x : op.w, op.y < op.h ? op.y : op.h, 0, 0 };
            area.w = (op.x > op.w ? op.x : op.w) - area.x + 1;
            area.h = (op.y > op.h ? op.y : op.h) - area.y + 1;
            break;
        case DRAW_BLIT: cv.blit(op.x, op.y, static_cast<const uint32_t*>(op.data), op.w, op.h); break;
        default: return false;
    }
    area = area.intersect(cv.clip);
    if (w->shown() && !area.empty()) dirty({ w->x + area.x, w->y + TITLE_H + area.y, area.w, area.h });
    return true;
}

bool compositor_poll(uint32_t pid, WinMsg& out) {
    for (Window& w : g_wins) {
        if (w.kind != Kind::Program || w.pid != pid || w.head == w.tail) continue;
        out = w.queue[w.tail];
        w.tail = (w.tail + 1) % MSG_QUEUE;
        if (out.message == WM_CLOSE) w.closeAsked = false;
        return true;
    }
    for (Window& w : g_wins) { // painting comes last, as in Windows
        if (w.kind != Kind::Program || w.pid != pid || !w.needsPaint || !w.visible) continue;
        w.needsPaint = false;
        out = { w.hwnd, WM_PAINT, 0, 0, scheduler_ticks(), g_mouseX, g_mouseY };
        return true;
    }
    return false;
}

bool compositor_window_info(uint32_t pid, uint32_t hwnd, WinInfo& out) {
    if (hwnd == 0) { // the screen itself
        out = { 0, 0, g_back.w, g_back.h, 1, 0 };
        return true;
    }
    Window* w = owned(pid, hwnd);
    if (!w) return false;
    int f = focused();
    out = { w->x, w->y, w->w, w->h, w->visible, f >= 0 && &g_wins[f] == w };
    return true;
}

bool compositor_set_title(uint32_t pid, uint32_t hwnd, const char* title) {
    Window* w = owned(pid, hwnd);
    if (!w) return false;
    str_copy(w->title, title, sizeof(w->title));
    dirty(w->frame());
    dirty(taskbar_rect());
    return true;
}

bool compositor_show(uint32_t pid, uint32_t hwnd, bool visible) {
    Window* w = owned(pid, hwnd);
    if (!w) return false;
    if (w->visible == visible) return true;
    int before = focused();
    w->visible = visible;
    w->minimized = false;
    dirty(w->frame());
    dirty(taskbar_rect());
    if (visible) bring_to_front(static_cast<int>(w - g_wins));
    focus_changed(before);
    return true;
}

bool compositor_invalidate(uint32_t pid, uint32_t hwnd) {
    Window* w = owned(pid, hwnd);
    if (w) w->needsPaint = true;
    return w != nullptr;
}

bool compositor_move(uint32_t pid, uint32_t hwnd, int x, int y) {
    Window* w = owned(pid, hwnd);
    if (w) move_window(*w, x, y);
    return w != nullptr;
}

} // namespace BriansKernel
