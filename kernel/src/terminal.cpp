// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "terminal.hpp"
#include "compositor.hpp"
#include "kutil.hpp"
#include "scheduler.hpp"

namespace {

using namespace BriansKernel;

constexpr int HISTORY_ROWS = 400;
constexpr uint32_t FG = 0xFFE2E8F0, CARET = 0xFF38B6FF;

char g_grid[HISTORY_ROWS][TERM_COLS]; // ring of lines
int  g_top = 0;        // absolute number of the first visible line
int  g_row = 0;        // absolute number of the cursor line
int  g_col = 0;
int  g_scrollBack = 0; // lines scrolled up from the live view

constexpr size_t LINE_CAP = 512;
char   g_line[LINE_CAP];
size_t g_len = 0, g_caret = 0;
bool   g_reading = false, g_lineReady = false, g_cancelled = false;
int    g_editRow = 0, g_editCol = 0;
size_t g_drawn = 0; // characters of g_line currently on screen
KMutex g_readLock;

constexpr int CMD_HISTORY = 32;
char g_cmds[CMD_HISTORY][LINE_CAP];
int  g_cmdCount = 0, g_cmdView = 0;

constexpr size_t TYPE_CAP = 1024;
char   g_typed[TYPE_CAP]; // input waiting for a reader
size_t g_typedHead = 0, g_typedTail = 0;

uint32_t g_foreground = 0;

// Where background output stopped, when it stopped in the middle of a line.
bool g_asyncPartial = false;
int  g_asyncRow = 0, g_asyncCol = 0;

char* row_ptr(int absRow) { return g_grid[absRow % HISTORY_ROWS]; }

void new_row() {
    g_col = 0;
    ++g_row;
    memset(row_ptr(g_row), ' ', TERM_COLS);
    if (g_row >= g_top + TERM_ROWS) g_top = g_row - TERM_ROWS + 1;
}

void put(char c) {
    if (c == '\n') { new_row(); return; }
    if (c == '\r') { g_col = 0; return; }
    if (c == '\t') { do put(' '); while (g_col % 8); return; }
    if (c == '\b') { if (g_col > 0) --g_col; return; }
    if (c < ' ' || c > '~') c = c == 0 || c == 7 ? '\0' : '?';
    if (!c) return;
    if (g_col == TERM_COLS) new_row();
    row_ptr(g_row)[g_col++] = c;
}

// Repaints the edited line from `from` and moves the cursor to the caret.
void redraw_line(size_t from) {
    auto place = [](size_t i) {
        int cell = g_editCol + static_cast<int>(i);
        g_row = g_editRow + cell / TERM_COLS;
        g_col = cell % TERM_COLS;
    };
    auto ensure = [&](size_t i) { // make sure the row for character i exists
        int row = g_editRow + (g_editCol + static_cast<int>(i)) / TERM_COLS;
        while (g_row < row) new_row();
    };
    ensure(from);
    for (size_t i = from; i < g_len || i < g_drawn; ++i) {
        ensure(i);
        place(i);
        row_ptr(g_row)[g_col] = i < g_len ? g_line[i] : ' ';
    }
    ensure(g_caret);
    g_drawn = g_len;
    place(g_caret);
    compositor_invalidate_terminal();
}

void set_line(const char* text) {
    str_copy(g_line, text, LINE_CAP);
    g_len = g_caret = str_len(g_line);
    redraw_line(0);
}

void remember(const char* line) {
    if (!*line || (g_cmdCount && str_eq(g_cmds[(g_cmdCount - 1) % CMD_HISTORY], line))) return;
    str_copy(g_cmds[g_cmdCount++ % CMD_HISTORY], line, LINE_CAP);
}

void finish_line() {
    g_caret = g_len;
    redraw_line(g_len);
    g_line[g_len] = '\0';
    put('\n');
    serial_print("\n");
    g_lineReady = true;
}

void edit_char(char c) {
    if (g_len + 2 >= LINE_CAP) return;
    memmove(g_line + g_caret + 1, g_line + g_caret, g_len - g_caret);
    g_line[g_caret++] = c;
    ++g_len;
    serial_putc(c);
    redraw_line(g_caret - 1);
}

void edit_erase(size_t at) {
    memmove(g_line + at, g_line + at + 1, g_len - at - 1);
    --g_len;
    redraw_line(at);
}

void input_char(char c) {
    if (!g_reading || g_lineReady) { // type-ahead
        size_t next = (g_typedHead + 1) % TYPE_CAP;
        if (next != g_typedTail) { g_typed[g_typedHead] = c; g_typedHead = next; }
        return;
    }
    if (c == '\r' || c == '\n') finish_line();
    else if (c == '\b' || c == 127) {
        if (g_caret > 0) { --g_caret; edit_erase(g_caret); serial_print("\b \b"); }
    } else if (c >= ' ' && c <= '~') edit_char(c);
}

// Output that arrives while someone is typing goes above the input line, which
// is lifted out of the way and put back underneath.
void write_above_input(const char* buf, size_t len) {
    char prompt[TERM_COLS];
    int promptLen = g_editCol;
    memcpy(prompt, row_ptr(g_editRow), static_cast<size_t>(promptLen));
    int lastRow = g_editRow + (g_editCol + static_cast<int>(g_len)) / TERM_COLS;
    for (int r = g_editRow; r <= lastRow; ++r) memset(row_ptr(r), ' ', TERM_COLS);
    g_row = g_asyncPartial ? g_asyncRow : g_editRow;
    g_col = g_asyncPartial ? g_asyncCol : 0;
    for (size_t i = 0; i < len; ++i) put(buf[i]);
    g_asyncPartial = g_col != 0;
    g_asyncRow = g_row;
    g_asyncCol = g_col;
    if (g_asyncPartial) new_row();
    for (int i = 0; i < promptLen; ++i) put(prompt[i]);
    g_editRow = g_row;
    g_editCol = g_col;
    g_drawn = 0;
    redraw_line(0);
}

void interrupt_input() {
    g_typedTail = g_typedHead;
    if (g_foreground) task_kill(g_foreground);
    else if (g_reading) g_cancelled = true;
    if (g_foreground || g_reading) {
        if (g_reading) { g_caret = g_len; redraw_line(g_len); g_cancelled = true; }
        console_print("^C\n");
    }
}

} // namespace

namespace BriansKernel {

void console_write(const char* buf, size_t len) {
    bool above = g_reading && !g_lineReady && !g_cancelled;
    if (above) write_above_input(buf, len);
    for (size_t i = 0; i < len; ++i) {
        if (!above) put(buf[i]);
        if (buf[i] == '\n') serial_putc('\r');
        if (buf[i]) serial_putc(buf[i]);
    }
    g_scrollBack = 0;
    compositor_invalidate_terminal();
}

void console_putchar(char c) { console_write(&c, 1); }
void console_print(const char* s) { console_write(s, str_len(s)); }

void console_print_u64(uint64_t v, size_t width, char pad) {
    char b[24];
    fmt_u64(b, v, width, pad);
    console_print(b);
}

void console_clear() {
    memset(g_grid, ' ', sizeof(g_grid));
    g_top = g_row = g_col = g_scrollBack = 0;
    compositor_invalidate_terminal();
}

size_t terminal_read_line(char* buf, size_t cap) {
    if (cap < 2) return 0;
    KMutexGuard guard(g_readLock);
    if (task_abort_requested()) return 0;
    g_len = g_caret = g_drawn = 0;
    if (g_col == TERM_COLS) new_row();
    g_editRow = g_row;
    g_editCol = g_col;
    g_lineReady = g_cancelled = false;
    g_cmdView = g_cmdCount;
    g_asyncPartial = false;
    g_reading = true;
    while (!g_lineReady && !g_cancelled && !task_abort_requested()) {
        if (g_typedTail != g_typedHead) {
            char c = g_typed[g_typedTail];
            g_typedTail = (g_typedTail + 1) % TYPE_CAP;
            input_char(c);
        } else {
            task_sleep(1);
        }
    }
    g_reading = false;
    if (!g_lineReady) return 0;
    if (!g_foreground) remember(g_line);
    size_t n = g_len < cap - 1 ? g_len : cap - 1;
    memcpy(buf, g_line, n);
    buf[n++] = '\n';
    if (n < cap) buf[n] = '\0';
    return n;
}

void terminal_key(const KeyEvent& e) {
    if (!e.down) return;
    if (e.ctrl && e.vk == 'C') { interrupt_input(); return; }
    if (e.vk == VK_PRIOR) { terminal_scroll(TERM_ROWS - 2); return; }
    if (e.vk == VK_NEXT) { terminal_scroll(-(TERM_ROWS - 2)); return; }
    bool editing = g_reading && !g_lineReady;
    if (editing) {
        g_scrollBack = 0;
        switch (e.vk) {
            case VK_LEFT:   if (g_caret > 0) --g_caret; redraw_line(g_caret); return;
            case VK_RIGHT:  if (g_caret < g_len) ++g_caret; redraw_line(g_caret); return;
            case VK_HOME:   g_caret = 0; redraw_line(0); return;
            case VK_END:    g_caret = g_len; redraw_line(g_len); return;
            case VK_DELETE: if (g_caret < g_len) edit_erase(g_caret); return;
            case VK_ESCAPE: set_line(""); return;
            case VK_UP:
                if (g_cmdView > 0 && g_cmdView > g_cmdCount - CMD_HISTORY) set_line(g_cmds[--g_cmdView % CMD_HISTORY]);
                return;
            case VK_DOWN:
                if (g_cmdView < g_cmdCount) ++g_cmdView;
                set_line(g_cmdView < g_cmdCount ? g_cmds[g_cmdView % CMD_HISTORY] : "");
                return;
            default: break;
        }
    }
    if (e.ch) input_char(e.ch);
}

void terminal_serial_input(char c) {
    if (c == 3) interrupt_input();
    else input_char(c);
}

void terminal_type(const char* text) {
    for (; *text; ++text) input_char(*text);
}

void terminal_scroll(int lines) {
    int limit = g_top < HISTORY_ROWS - TERM_ROWS ? g_top : HISTORY_ROWS - TERM_ROWS;
    g_scrollBack += lines;
    if (g_scrollBack > limit) g_scrollBack = limit;
    if (g_scrollBack < 0) g_scrollBack = 0;
    compositor_invalidate_terminal();
}

void terminal_set_foreground(uint32_t pid) { g_foreground = pid; }

void terminal_render(Canvas& cv, int x, int y, bool focused) {
    int first = g_top - g_scrollBack;
    for (int r = 0; r < TERM_ROWS; ++r) {
        if (first + r > g_row) break;
        cv.text(x, y + r * 16, row_ptr(first + r), TERM_COLS, FG);
    }
    int cr = g_row - first;
    if (cr >= 0 && cr < TERM_ROWS) {
        int col = g_col < TERM_COLS ? g_col : TERM_COLS - 1;
        Rect caret{ x + col * 8, y + cr * 16 + 13, 8, 2 };
        if (focused) cv.fill(caret, CARET);
        else cv.fill(caret, 0xFF475569);
    }
}

} // namespace BriansKernel
