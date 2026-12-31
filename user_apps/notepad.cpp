// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

// Notepad. Plain Win32: it also builds and runs on real Windows.
#include <windows.h>

namespace {

constexpr int CW = 8, CH = 16, PAD = 8, STATUS = 24;
constexpr int CAP = 1 << 20; // largest file, 1 MiB

char* g_text = nullptr; // line ends are kept as \n and written back as \r\n
int   g_len = 0, g_caret = 0, g_top = 0, g_left = 0, g_want = -1;
char  g_path[MAX_PATH] = "";
bool  g_dirty = false, g_naming = false, g_closeAfterSave = false;
char  g_name[MAX_PATH] = "";
char  g_note[80] = "Ctrl+S save   Ctrl+N new   Ctrl+O open";
bool  g_opening = false;

void note(const char* s) { lstrcpyA(g_note, s); }

void set_title(HWND h) {
    char t[MAX_PATH + 16] = "";
    if (g_dirty) lstrcpyA(t, "*");
    lstrcatA(t, g_path[0] ? g_path : "Untitled");
    lstrcatA(t, " - Notepad");
    SetWindowTextA(h, t);
}

void view(HWND h, int& rows, int& cols) {
    RECT r;
    GetClientRect(h, &r);
    rows = (r.bottom - STATUS - 2 * PAD) / CH;
    cols = (r.right - 2 * PAD) / CW;
}

int line_start(int i) { while (i > 0 && g_text[i - 1] != '\n') --i; return i; }
int line_end(int i) { while (i < g_len && g_text[i] != '\n') ++i; return i; }
int line_number(int i) { int n = 0; for (int k = 0; k < i; ++k) n += g_text[k] == '\n'; return n; }

void reveal(HWND h) {
    int rows, cols, line = line_number(g_caret), col = g_caret - line_start(g_caret);
    view(h, rows, cols);
    if (line < g_top) g_top = line;
    if (line >= g_top + rows) g_top = line - rows + 1;
    if (col < g_left) g_left = col;
    if (col >= g_left + cols) g_left = col - cols + 1;
    InvalidateRect(h, nullptr, TRUE);
}

bool load(const char* path) {
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD got = 0;
    bool ok = GetFileSize(f, nullptr) < CAP && ReadFile(f, g_text, CAP - 1, &got, nullptr);
    CloseHandle(f);
    if (!ok) { got = 0; note("That file is too large (1 MB is the limit)."); }
    g_len = 0;
    for (DWORD i = 0; i < got; ++i) if (g_text[i] != '\r') g_text[g_len++] = g_text[i] == '\t' ? ' ' : g_text[i];
    g_caret = g_top = g_left = 0;
    g_dirty = false;
    return ok;
}

bool save(HWND h) {
    HANDLE f = CreateFileA(g_path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    bool ok = f != INVALID_HANDLE_VALUE;
    DWORD done;
    for (int i = 0; i < g_len && ok;) {
        int e = line_end(i);
        if (e > i) ok = WriteFile(f, g_text + i, (DWORD)(e - i), &done, nullptr) && done == (DWORD)(e - i);
        if (ok && e < g_len) ok = WriteFile(f, "\r\n", 2, &done, nullptr) && done == 2;
        i = e + 1;
    }
    if (f != INVALID_HANDLE_VALUE && !CloseHandle(f)) ok = false; // the disk write happens here
    if (ok) { g_dirty = false; note("Saved."); }
    else MessageBoxA(h, "The file could not be saved.\nCheck the name (drive D: needs 8.3 names, like NOTES.TXT) and the free space.", "Notepad", MB_OK | MB_ICONERROR);
    set_title(h);
    InvalidateRect(h, nullptr, TRUE);
    return ok;
}

void ask_name(HWND h, bool opening) {
    g_naming = true;
    g_opening = opening;
    lstrcpyA(g_name, g_path[0] && !opening ? g_path : "D:\\");
    InvalidateRect(h, nullptr, TRUE);
}

bool request_save(HWND h) {
    if (!g_path[0]) { ask_name(h, false); return false; }
    return save(h);
}

// Returns true when it is safe to drop the current text.
bool may_discard(HWND h) {
    if (!g_dirty) return true;
    int r = MessageBoxA(h, "Do you want to save your changes?", "Notepad", MB_YESNOCANCEL | MB_ICONQUESTION);
    return r == IDNO || (r == IDYES && request_save(h));
}

void insert(char c) {
    if (g_len + 1 >= CAP) { note("The file is full (1 MB)."); return; }
    for (int i = g_len; i > g_caret; --i) g_text[i] = g_text[i - 1];
    g_text[g_caret++] = c;
    ++g_len;
    g_dirty = true;
}
void erase(int at) {
    if (at < 0 || at >= g_len) return;
    for (int i = at; i + 1 < g_len; ++i) g_text[i] = g_text[i + 1];
    --g_len;
    g_dirty = true;
}

void vertical(int by) {
    int col = g_want >= 0 ? g_want : g_caret - line_start(g_caret);
    for (; by < 0; ++by) { int s = line_start(g_caret); if (!s) break; g_caret = line_start(s - 1); }
    for (; by > 0; --by) { int e = line_end(g_caret); if (e == g_len) break; g_caret = e + 1; }
    int s = line_start(g_caret), e = line_end(s);
    g_caret = s + col < e ? s + col : e;
    g_want = col;
}

void on_key(HWND h, int vk) {
    int rows, cols;
    view(h, rows, cols);
    bool ctrl = GetKeyState(VK_CONTROL) < 0;
    int want = g_want;
    g_want = -1;
    switch (vk) {
        case VK_LEFT: if (g_caret) --g_caret; break;
        case VK_RIGHT: if (g_caret < g_len) ++g_caret; break;
        case VK_UP: g_want = want; vertical(-1); break;
        case VK_DOWN: g_want = want; vertical(1); break;
        case VK_PRIOR: g_want = want; vertical(-rows); break;
        case VK_NEXT: g_want = want; vertical(rows); break;
        case VK_HOME: g_caret = ctrl ? 0 : line_start(g_caret); break;
        case VK_END: g_caret = ctrl ? g_len : line_end(g_caret); break;
        case VK_DELETE: erase(g_caret); set_title(h); break;
        default: g_want = want; return;
    }
    reveal(h);
}

void on_name_char(HWND h, char c) {
    int n = lstrlenA(g_name);
    if (c == 27) { g_naming = g_closeAfterSave = false; }
    else if (c == '\b') { if (n) g_name[n - 1] = 0; }
    else if (c == '\r') {
        g_naming = false;
        if (g_opening) {
            if (load(g_name)) { lstrcpyA(g_path, g_name); note("Opened."); }
            else note("That file could not be opened.");
            set_title(h);
        } else {
            char old[MAX_PATH];
            lstrcpyA(old, g_path);
            lstrcpyA(g_path, g_name);
            if (!save(h)) { lstrcpyA(g_path, old); set_title(h); }
            else if (g_closeAfterSave) { DestroyWindow(h); return; }
            g_closeAfterSave = false;
        }
    } else if (c >= ' ' && n < 200) { g_name[n] = c; g_name[n + 1] = 0; }
    InvalidateRect(h, nullptr, TRUE);
}

void on_char(HWND h, char c) {
    if (g_naming) { on_name_char(h, c); return; }
    if (c == 19) { request_save(h); return; }
    if (c == 14) { if (may_discard(h)) { g_len = g_caret = g_top = g_left = 0; g_path[0] = 0; g_dirty = false; note("New file."); } }
    else if (c == 15) { if (may_discard(h)) ask_name(h, true); }
    else if (c == '\r') insert('\n');
    else if (c == '\t') for (int i = 0; i < 4; ++i) insert(' ');
    else if (c == '\b') { if (g_caret) erase(--g_caret); }
    else if (c >= ' ' && c < 127) insert(c);
    else return;
    g_want = -1;
    set_title(h);
    reveal(h);
}

void paint(HWND h) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT r;
    GetClientRect(h, &r);
    int rows, cols;
    view(h, rows, cols);
    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, GetStockObject(SYSTEM_FIXED_FONT));

    int i = 0;
    for (int n = 0; n < g_top && i < g_len; ++n) i = line_end(i) + 1;
    HBRUSH ink = CreateSolidBrush(RGB(0, 90, 200));
    for (int row = 0; row < rows && i <= g_len; ++row) {
        int e = line_end(i), from = i + g_left, n = e - from;
        if (n > cols) n = cols;
        if (n > 0) TextOutA(dc, PAD, PAD + row * CH, g_text + from, n);
        if (g_caret >= i && g_caret <= e && !g_naming) {
            int x = PAD + (g_caret - i - g_left) * CW;
            RECT c = { x, PAD + row * CH, x + 2, PAD + row * CH + CH };
            FillRect(dc, &c, ink);
        }
        i = e + 1;
    }
    DeleteObject(ink);

    RECT s = { 0, r.bottom - STATUS, r.right, r.bottom };
    HBRUSH bar = CreateSolidBrush(g_naming ? RGB(255, 243, 200) : RGB(236, 239, 244));
    FillRect(dc, &s, bar);
    DeleteObject(bar);
    char line[MAX_PATH + 64];
    if (g_naming) {
        lstrcpyA(line, g_opening ? "Open file: " : "Save as: ");
        lstrcatA(line, g_name);
        lstrcatA(line, "_   (Enter / Esc)");
    } else {
        lstrcpyA(line, g_note);
    }
    TextOutA(dc, PAD, r.bottom - STATUS + 4, line, lstrlenA(line));
    if (!g_naming) {
        int n = wsprintfA(line, "Ln %d, Col %d", line_number(g_caret) + 1, g_caret - line_start(g_caret) + 1);
        TextOutA(dc, r.right - PAD - n * CW, r.bottom - STATUS + 4, line, n);
    }
    EndPaint(h, &ps);
}

LRESULT CALLBACK proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
        case WM_PAINT: paint(h); return 0;
        case WM_KEYDOWN: if (!g_naming) on_key(h, (int)wp); return 0;
        case WM_CHAR: on_char(h, (char)wp); return 0;
        case WM_LBUTTONDOWN: {
            int row = ((SHORT)HIWORD(lp) - PAD) / CH + g_top, col = ((SHORT)LOWORD(lp) - PAD + CW / 2) / CW + g_left, i = 0;
            if (g_naming) return 0;
            for (; row > 0 && line_end(i) < g_len; --row) i = line_end(i) + 1;
            int e = line_end(i);
            g_caret = i + (col < 0 ? 0 : col) < e ? i + (col < 0 ? 0 : col) : e;
            g_want = -1;
            reveal(h);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            int last = line_number(g_len);
            g_top -= (SHORT)HIWORD(wp) / 120 * 3;
            g_top = g_top < 0 ? 0 : g_top > last ? last : g_top;
            InvalidateRect(h, nullptr, TRUE);
            return 0;
        }
        case WM_CLOSE:
            if (may_discard(h)) DestroyWindow(h);
            else if (g_naming) g_closeAfterSave = true; // finish once a name was given
            return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
        default: return DefWindowProcA(h, m, wp, lp);
    }
}

} // namespace

extern "C" void WinMainCRTStartup() {
    g_text = (char*)HeapAlloc(GetProcessHeap(), 0, CAP);
    if (!g_text) ExitProcess(1);

    // Everything after the program name is the file name, quotes optional.
    const char* s = GetCommandLineA();
    bool quoted = *s == '"';
    if (quoted) ++s;
    while (*s && *s != (quoted ? '"' : ' ')) ++s;
    if (quoted && *s) ++s;
    while (*s == ' ') ++s;
    quoted = *s == '"';
    if (quoted) ++s;
    int n = 0;
    while (*s && !(quoted && *s == '"') && n < MAX_PATH - 1) g_path[n++] = *s++;
    while (!quoted && n && g_path[n - 1] == ' ') --n;
    g_path[n] = 0;
    if (n && !load(g_path) && GetFileAttributesA(g_path) == INVALID_FILE_ATTRIBUTES) note("New file. Ctrl+S creates it.");

    WNDCLASSA wc = {};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = "BriansNotepad";
    RegisterClassA(&wc);
    HWND h = CreateWindowExA(0, "BriansNotepad", "Notepad", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 660, 454, nullptr, nullptr, wc.hInstance, nullptr);
    if (!h) ExitProcess(1);
    set_title(h);
    ShowWindow(h, SW_SHOW);
    MSG msg;
    while (GetMessageA(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageA(&msg); }
    ExitProcess((UINT)msg.wParam);
}
