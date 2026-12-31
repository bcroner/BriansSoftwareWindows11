// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "brsys.hpp"
#include "format.hpp"

using namespace br;

namespace {

constexpr int TITLE_H = 34; // drawn by the kernel's compositor
constexpr int MAX_CLASSES = 32, MAX_WND = 16, MAX_TIMERS = 16, MAX_POSTED = 64;

struct Class { char name[64]; WNDPROC proc; HBRUSH brush; bool used; };
struct Wnd { HWND h; WNDPROC proc; HBRUSH brush; LONG_PTR user; char title[64]; int w, hgt; bool shown; };
struct Timer { HWND h; UINT_PTR id; UINT ms; ULONGLONG due; TIMERPROC fn; bool used; };

Class g_classes[MAX_CLASSES];
Wnd   g_wnds[MAX_WND];
Timer g_timers[MAX_TIMERS];
MSG   g_posted[MAX_POSTED];
int   g_pHead = 0, g_pTail = 0;
bool  g_quit = false;
int   g_quitCode = 0;
bool  g_translated = false; // TranslateMessage saw the key press that a WM_CHAR belongs to
bool  g_keys[256];
DeviceContext g_dcs[16];

Wnd* find(HWND h) { for (Wnd& w : g_wnds) if (h && w.h == h) return &w; return nullptr; }

Class* find_class(LPCSTR name) {
    if ((uintptr_t)name < 0x10000) { // an atom from RegisterClass
        size_t i = (uintptr_t)name - 0xC000;
        return i < MAX_CLASSES && g_classes[i].used ? &g_classes[i] : nullptr;
    }
    for (Class& c : g_classes) if (c.used && ieq(c.name, name)) return &c;
    return nullptr;
}

ATOM add_class(LPCSTR name, WNDPROC proc, HBRUSH brush) {
    if (!name || (uintptr_t)name < 0x10000 || !proc) { SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    if (find_class(name)) { SetLastError(1410); return 0; } // ERROR_CLASS_ALREADY_EXISTS
    for (int i = 0; i < MAX_CLASSES; ++i) {
        if (g_classes[i].used) continue;
        copy(g_classes[i].name, name, sizeof(g_classes[i].name));
        g_classes[i].proc = proc;
        g_classes[i].brush = brush;
        g_classes[i].used = true;
        return (ATOM)(0xC000 + i);
    }
    SetLastError(ERROR_NOT_ENOUGH_MEMORY);
    return 0;
}

COLORREF sys_color(int i) {
    switch (i) {
        case 5: case 14: return 0xFFFFFF; // window, highlighted text
        case 8: case 18: return 0x000000; // window text, button text
        case 13: return 0xD77800;         // highlight
        case 16: return 0xA0A0A0;
        default: return 0xF0F0F0;
    }
}

// Class brushes may be a real brush or COLOR_x + 1.
COLORREF brush_color(HBRUSH b, bool& none) {
    none = false;
    if ((uintptr_t)b <= 32) { none = !b; return b ? sys_color((int)(uintptr_t)b - 1) : 0; }
    GdiObject* o = (GdiObject*)b;
    none = o->null;
    return o->color;
}

LRESULT call(Wnd* w, UINT m, WPARAM wp, LPARAM lp) { return w->proc(w->h, m, wp, lp); }

// Fetches the next message without blocking longer than `wait` milliseconds.
bool fetch(MSG* out, DWORD wait, bool remove) {
    static MSG held;
    static bool haveHeld = false;
    ULONGLONG start = GetTickCount64();
    for (;;) {
        if (haveHeld) { *out = held; if (remove) haveHeld = false; return true; }
        if (g_pTail != g_pHead) {
            *out = g_posted[g_pTail];
            if (remove) g_pTail = (g_pTail + 1) % MAX_POSTED;
            return true;
        }
        if (g_quit) {
            *out = {};
            out->message = WM_QUIT;
            out->wParam = (WPARAM)g_quitCode;
            if (remove) g_quit = false;
            return true;
        }
        ULONGLONG now = GetTickCount64();
        ULONGLONG limit = wait == INFINITE ? ~0ULL : start + wait;
        for (Timer& t : g_timers) {
            if (!t.used) continue;
            if (t.due <= now) {
                t.due = now + t.ms;
                held = { t.h, WM_TIMER, t.id, (LPARAM)t.fn, (DWORD)now, { 0, 0 } };
                haveHeld = true;
                break;
            }
            if (t.due < limit) limit = t.due;
        }
        WinMsg k;
        DWORD ms = haveHeld ? 0 : limit == ~0ULL ? INFINITE : limit > now ? (DWORD)(limit - now) : 0;
        if (sys(SYS_WIN_POLL, &k, ms)) {
            if (k.message == WM_KEYDOWN || k.message == WM_KEYUP) { g_keys[k.wParam & 255] = k.message == WM_KEYDOWN; if (k.message == WM_KEYDOWN) g_translated = false; }
            if (k.message == WM_CHAR && !g_translated) continue;
            MSG m{ (HWND)(uintptr_t)k.hwnd, k.message, k.wParam, k.lParam, (DWORD)(k.tick * 10), { k.x, k.y } };
            *out = m;
            if (!remove) { if (haveHeld) PostMessageA(held.hwnd, held.message, held.wParam, held.lParam); held = m; haveHeld = true; }
            return true;
        }
        if (haveHeld) continue;
        if (GetTickCount64() >= limit && wait != INFINITE && GetTickCount64() >= start + wait) return false;
    }
}

HDC make_dc(HWND h) {
    for (DeviceContext& d : g_dcs) {
        if (d.used) continue;
        d = { h, 0, 0xFFFFFF, OPAQUE, (GdiObject*)GetStockObject(WHITE_BRUSH), (GdiObject*)GetStockObject(BLACK_PEN),
              (GdiObject*)GetStockObject(SYSTEM_FONT), { 0, 0 }, true };
        return &d;
    }
    return nullptr;
}

void erase(Wnd* w) {
    bool none;
    COLORREF c = brush_color(w->brush, none);
    if (!none) draw(w->h, DRAW_RECT, 0, 0, w->w, w->hgt, argb(c));
}

// ---- MessageBox ----
struct Box { const char* text; int buttons[3]; int count, result, width, height; bool done; };
const char* button_name(int id) { return id == IDOK ? "OK" : id == IDCANCEL ? "Cancel" : id == IDYES ? "Yes" : "No"; }
RECT box_button(const Box& b, int i) {
    int x = b.width - (b.count - i) * 100 - 6;
    return { x, b.height - 44, x + 90, b.height - 14 };
}
LRESULT box_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    Box* b = (Box*)GetWindowLongPtrA(h, GWLP_USERDATA);
    if (m == WM_CREATE) { SetWindowLongPtrA(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTA*)lp)->lpCreateParams); return 0; }
    if (!b) return DefWindowProcA(h, m, wp, lp);
    auto finish = [&](int r) { b->result = r; b->done = true; };
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        SetBkMode(dc, TRANSPARENT);
        RECT r{ 20, 18, b->width - 20, b->height - 54 };
        DrawTextA(dc, b->text, -1, &r, DT_WORDBREAK);
        for (int i = 0; i < b->count; ++i) {
            RECT br = box_button(*b, i);
            HBRUSH fill = CreateSolidBrush(i == 0 ? RGB(0, 120, 215) : RGB(225, 225, 225));
            FillRect(dc, &br, fill);
            DeleteObject(fill);
            SetTextColor(dc, i == 0 ? RGB(255, 255, 255) : RGB(0, 0, 0));
            DrawTextA(dc, button_name(b->buttons[i]), -1, &br, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        EndPaint(h, &ps);
        return 0;
    }
    if (m == WM_LBUTTONUP) {
        POINT p{ (SHORT)LOWORD(lp), (SHORT)HIWORD(lp) };
        for (int i = 0; i < b->count; ++i) { RECT r = box_button(*b, i); if (PtInRect(&r, p)) finish(b->buttons[i]); }
        return 0;
    }
    if (m == WM_KEYDOWN && wp == VK_RETURN) { finish(b->buttons[0]); return 0; }
    if (m == WM_CLOSE || (m == WM_KEYDOWN && wp == VK_ESCAPE)) {
        for (int i = 0; i < b->count; ++i) if (b->buttons[i] == IDCANCEL) finish(IDCANCEL);
        if (b->count == 1) finish(IDOK);
        return 0;
    }
    return DefWindowProcA(h, m, wp, lp);
}

// Lays text out in a box; draws when `d` is set. Returns the number of lines.
int layout(DeviceContext* d, const char* s, int n, const RECT& r, UINT f, int& widest) {
    int cols = (r.right - r.left) / 8, lines = 0, i = 0;
    widest = 0;
    int y = r.top;
    if ((f & DT_SINGLELINE) && (f & DT_VCENTER)) y = r.top + (r.bottom - r.top - 16) / 2;
    if ((f & DT_SINGLELINE) && (f & DT_BOTTOM)) y = r.bottom - 16;
    while (i < n) {
        int end = i;
        while (end < n && ((f & DT_SINGLELINE) || s[end] != '\n')) ++end;
        int stop = end;
        if ((f & DT_WORDBREAK) && !(f & DT_SINGLELINE) && cols > 0 && end - i > cols) {
            stop = i + cols;
            while (stop > i && s[stop] != ' ') --stop;
            if (stop == i) stop = i + cols;
        }
        int count = stop - i;
        if (count && s[stop - 1] == '\r') --count;
        if (count > widest) widest = count;
        if (d) {
            int x = r.left;
            if (f & DT_CENTER) x += (r.right - r.left - count * 8) / 2;
            if (f & DT_RIGHT) x = r.right - count * 8;
            if (y < r.bottom) TextOutA(d, x, y, s + i, count);
        }
        ++lines;
        y += 16;
        i = stop;
        if (i < n && (s[i] == '\n' || (stop != end && s[i] == ' '))) ++i;
    }
    return lines;
}

} // namespace

extern "C" {

ATOM RegisterClassA(const WNDCLASSA* c) { return add_class(c->lpszClassName, c->lpfnWndProc, c->hbrBackground); }
ATOM RegisterClassExA(const WNDCLASSEXA* c) { return add_class(c->lpszClassName, c->lpfnWndProc, c->hbrBackground); }
BOOL UnregisterClassA(LPCSTR n, HINSTANCE) { Class* c = find_class(n); if (c) c->used = false; return c != nullptr; }

HWND CreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR title, DWORD style, int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, LPVOID param) {
    Class* c = find_class(cls);
    if (!c) { SetLastError(1407); return nullptr; } // ERROR_CANNOT_FIND_WND_CLASS
    if (style & WS_CHILD) { SetLastError(ERROR_CALL_NOT_IMPLEMENTED); return nullptr; } // child windows do not exist yet
    Wnd* slot = nullptr;
    for (Wnd& q : g_wnds) if (!q.h && !slot) slot = &q;
    if (!slot) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return nullptr; }
    // Win32 sizes include the frame; the compositor wants the client area.
    int cw = w == CW_USEDEFAULT ? 640 : w, ch = (h == CW_USEDEFAULT || w == CW_USEDEFAULT) ? 420 : h - TITLE_H;
    uint32_t id = (uint32_t)sys(SYS_WIN_CREATE, title ? title : "", x == CW_USEDEFAULT ? -1 : x, x == CW_USEDEFAULT ? -1 : y, cw, ch);
    if (!id) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return nullptr; }
    WinInfo wi;
    sys(SYS_WIN_INFO, id, &wi);
    *slot = { (HWND)(uintptr_t)id, c->proc, c->brush, 0, {}, wi.w, wi.h, false };
    copy(slot->title, title, sizeof(slot->title));
    HWND hwnd = slot->h;
    erase(slot);
    CREATESTRUCTA cs{ param, inst, menu, parent, h, w, y, x, (LONG)style, title, cls, ex };
    if (call(slot, WM_CREATE, 0, (LPARAM)&cs) == -1) { DestroyWindow(hwnd); return nullptr; }
    if (!find(hwnd)) return nullptr;
    call(slot, WM_SIZE, 0, MAKELPARAM(wi.w, wi.h));
    if (style & WS_VISIBLE) ShowWindow(hwnd, SW_SHOW);
    return hwnd;
}
BOOL DestroyWindow(HWND h) {
    Wnd* w = find(h);
    if (!w) { SetLastError(1400); return FALSE; } // ERROR_INVALID_WINDOW_HANDLE
    call(w, WM_DESTROY, 0, 0);
    for (Timer& t : g_timers) if (t.h == h) t.used = false;
    sys(SYS_WIN_DESTROY, hwnd32(h));
    w->h = nullptr;
    return TRUE;
}
BOOL IsWindow(HWND h) { return find(h) != nullptr; }
BOOL ShowWindow(HWND h, int how) {
    Wnd* w = find(h);
    if (!w) return FALSE;
    BOOL was = w->shown;
    w->shown = how != SW_HIDE;
    if (w->shown != (bool)was) call(w, WM_SHOWWINDOW, w->shown, 0);
    sys(SYS_WIN_SET, hwnd32(h), WINSET_SHOW, w->shown);
    return was;
}
BOOL InvalidateRect(HWND h, const RECT*, BOOL) { return (BOOL)sys(SYS_WIN_SET, hwnd32(h), WINSET_INVALIDATE); }
BOOL UpdateWindow(HWND h) { Wnd* w = find(h); if (w && w->shown) call(w, WM_PAINT, 0, 0); return w != nullptr; }

BOOL GetMessageA(MSG* m, HWND, UINT lo, UINT hi) {
    do fetch(m, INFINITE, true);
    while ((lo || hi) && m->message != WM_QUIT && (m->message < lo || m->message > hi));
    return m->message != WM_QUIT;
}
BOOL PeekMessageA(MSG* m, HWND, UINT, UINT, UINT flags) { return fetch(m, 0, flags & PM_REMOVE); }
BOOL TranslateMessage(const MSG* m) { if (m->message != WM_KEYDOWN) return FALSE; g_translated = true; return TRUE; }
LRESULT DispatchMessageA(const MSG* m) {
    if (m->message == WM_TIMER && m->lParam) { ((TIMERPROC)m->lParam)(m->hwnd, WM_TIMER, m->wParam, GetTickCount()); return 0; }
    Wnd* w = find(m->hwnd);
    return w ? call(w, m->message, m->wParam, m->lParam) : 0;
}
BOOL PostMessageA(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    int next = (g_pHead + 1) % MAX_POSTED;
    if (next == g_pTail) { SetLastError(1816); return FALSE; } // ERROR_NOT_ENOUGH_QUOTA
    g_posted[g_pHead] = { h, m, wp, lp, GetTickCount(), { 0, 0 } };
    g_pHead = next;
    return TRUE;
}
LRESULT SendMessageA(HWND h, UINT m, WPARAM wp, LPARAM lp) { Wnd* w = find(h); return w ? call(w, m, wp, lp) : 0; }
void PostQuitMessage(int code) { g_quit = true; g_quitCode = code; }
LRESULT CallWindowProcA(WNDPROC p, HWND h, UINT m, WPARAM wp, LPARAM lp) { return p(h, m, wp, lp); }
LRESULT DefWindowProcA(HWND h, UINT m, WPARAM, LPARAM lp) {
    switch (m) {
        case WM_CLOSE: DestroyWindow(h); return 0;
        case WM_PAINT: { PAINTSTRUCT ps; BeginPaint(h, &ps); EndPaint(h, &ps); return 0; }
        case WM_ERASEBKGND: if (Wnd* w = find(h)) erase(w); return 1;
        case WM_SETTEXT: return SetWindowTextA(h, (LPCSTR)lp);
        default: return 0;
    }
}

HDC GetDC(HWND h) { return find(h) ? make_dc(h) : nullptr; }
int ReleaseDC(HWND, HDC d) { if (d) ((DeviceContext*)d)->used = false; return d != nullptr; }
HDC BeginPaint(HWND h, PAINTSTRUCT* ps) {
    Wnd* w = find(h);
    if (!w) return nullptr;
    *ps = {};
    call(w, WM_ERASEBKGND, 0, 0);
    ps->hdc = make_dc(h);
    ps->rcPaint = { 0, 0, w->w, w->hgt };
    return ps->hdc;
}
BOOL EndPaint(HWND h, const PAINTSTRUCT* ps) { ReleaseDC(h, ps->hdc); return TRUE; }

BOOL GetClientRect(HWND h, RECT* r) { Wnd* w = find(h); if (!w) return FALSE; *r = { 0, 0, w->w, w->hgt }; return TRUE; }
BOOL GetWindowRect(HWND h, RECT* r) {
    WinInfo i;
    if (!sys(SYS_WIN_INFO, hwnd32(h), &i)) return FALSE;
    *r = { i.x, i.y, i.x + i.w, i.y + i.h + TITLE_H };
    return TRUE;
}
BOOL AdjustWindowRectEx(RECT* r, DWORD, BOOL, DWORD) { r->top -= TITLE_H; return TRUE; }
BOOL AdjustWindowRect(RECT* r, DWORD s, BOOL m) { return AdjustWindowRectEx(r, s, m, 0); }
BOOL SetWindowPos(HWND h, HWND, int x, int y, int, int, UINT f) { return f & SWP_NOMOVE ? find(h) != nullptr : (BOOL)sys(SYS_WIN_SET, hwnd32(h), WINSET_MOVE, x, y); }
BOOL MoveWindow(HWND h, int x, int y, int, int, BOOL) { return (BOOL)sys(SYS_WIN_SET, hwnd32(h), WINSET_MOVE, x, y); }
BOOL SetWindowTextA(HWND h, LPCSTR s) {
    Wnd* w = find(h);
    if (!w) return FALSE;
    copy(w->title, s, sizeof(w->title));
    return (BOOL)sys(SYS_WIN_SET, hwnd32(h), WINSET_TITLE, w->title);
}
int GetWindowTextA(HWND h, LPSTR out, int cap) { Wnd* w = find(h); if (!w || cap <= 0) return 0; copy(out, w->title, (size_t)cap); return (int)len(out); }
LONG_PTR GetWindowLongPtrA(HWND h, int i) { Wnd* w = find(h); return !w ? 0 : i == GWLP_USERDATA ? w->user : i == GWLP_WNDPROC ? (LONG_PTR)w->proc : 0; }
LONG_PTR SetWindowLongPtrA(HWND h, int i, LONG_PTR v) {
    Wnd* w = find(h);
    if (!w) return 0;
    LONG_PTR old = GetWindowLongPtrA(h, i);
    if (i == GWLP_USERDATA) w->user = v;
    if (i == GWLP_WNDPROC) w->proc = (WNDPROC)v;
    return old;
}

int FillRect(HDC d, const RECT* r, HBRUSH b) {
    bool none;
    COLORREF c = brush_color(b, none);
    if (!none) draw(((DeviceContext*)d)->hwnd, DRAW_RECT, r->left, r->top, r->right - r->left, r->bottom - r->top, argb(c));
    return 1;
}
int FrameRect(HDC d, const RECT* r, HBRUSH b) {
    RECT s[4] = { { r->left, r->top, r->right, r->top + 1 }, { r->left, r->bottom - 1, r->right, r->bottom },
                  { r->left, r->top, r->left + 1, r->bottom }, { r->right - 1, r->top, r->right, r->bottom } };
    for (RECT& e : s) FillRect(d, &e, b);
    return 1;
}
int DrawTextA(HDC d, LPCSTR s, int n, RECT* r, UINT f) {
    if (n < 0) n = (int)len(s);
    int widest, lines = layout(f & DT_CALCRECT ? nullptr : (DeviceContext*)d, s, n, *r, f, widest);
    if (f & DT_CALCRECT) { r->right = r->left + widest * 8; r->bottom = r->top + lines * 16; }
    return lines * 16;
}

int MessageBoxA(HWND, LPCSTR text, LPCSTR title, UINT type) {
    static bool registered = false;
    if (!registered) registered = add_class("BriansMessageBox", box_proc, (HBRUSH)(COLOR_BTNFACE + 1)) != 0;
    Box b{};
    b.text = text ? text : "";
    switch (type & 15) {
        case MB_OKCANCEL: b.count = 2; b.buttons[0] = IDOK; b.buttons[1] = IDCANCEL; break;
        case MB_YESNO: b.count = 2; b.buttons[0] = IDYES; b.buttons[1] = IDNO; break;
        case MB_YESNOCANCEL: b.count = 3; b.buttons[0] = IDYES; b.buttons[1] = IDNO; b.buttons[2] = IDCANCEL; break;
        default: b.count = 1; b.buttons[0] = IDOK;
    }
    RECT r{ 0, 0, 480, 0 };
    DrawTextA(nullptr, b.text, -1, &r, DT_WORDBREAK | DT_CALCRECT);
    b.width = r.right + 40 < 330 ? 330 : r.right + 40;
    b.height = r.bottom + 84;
    HWND h = CreateWindowExA(0, "BriansMessageBox", title ? title : "Error", WS_VISIBLE, (GetSystemMetrics(SM_CXSCREEN) - b.width) / 2,
                             (GetSystemMetrics(SM_CYSCREEN) - b.height) / 2 - 60, b.width, b.height + TITLE_H, nullptr, nullptr, nullptr, &b);
    if (!h) return 0;
    MSG m;
    bool quit = false;
    while (!b.done) {
        if (!GetMessageA(&m, nullptr, 0, 0)) { quit = true; break; }
        // Other windows of this program may repaint but take no input meanwhile.
        if (m.hwnd == h || m.message == WM_PAINT || m.message == WM_TIMER) { TranslateMessage(&m); DispatchMessageA(&m); }
    }
    DestroyWindow(h);
    if (quit) PostQuitMessage((int)m.wParam);
    return b.result;
}

UINT_PTR SetTimer(HWND h, UINT_PTR id, UINT ms, TIMERPROC fn) {
    Timer* slot = nullptr;
    static UINT_PTR next = 0x7000;
    for (Timer& t : g_timers) if (t.used && t.h == h && t.id == id && id) slot = &t;
    for (Timer& t : g_timers) if (!slot && !t.used) slot = &t;
    if (!slot) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return 0; }
    if (!h || !id) id = id ? id : next++;
    *slot = { h, id, ms < 10 ? 10 : ms, GetTickCount64() + ms, fn, true };
    return id;
}
BOOL KillTimer(HWND h, UINT_PTR id) { for (Timer& t : g_timers) if (t.used && t.h == h && t.id == id) { t.used = false; return TRUE; } return FALSE; }

HCURSOR LoadCursorA(HINSTANCE, LPCSTR) { return (HCURSOR)1; } // the system has one cursor and no icons
HICON LoadIconA(HINSTANCE, LPCSTR) { return (HICON)1; }
HCURSOR SetCursor(HCURSOR) { return (HCURSOR)1; }
SHORT GetKeyState(int vk) { return g_keys[vk & 255] ? (SHORT)0x8000 : 0; }
SHORT GetAsyncKeyState(int vk) { return GetKeyState(vk); }
int GetSystemMetrics(int i) {
    WinInfo screen; // window 0 describes the screen
    sys(SYS_WIN_INFO, 0, &screen);
    switch (i) { case SM_CXSCREEN: return screen.w; case SM_CYSCREEN: return screen.h; case SM_CYCAPTION: return TITLE_H; default: return 0; }
}
DWORD GetSysColor(int i) { return sys_color(i); }
HBRUSH GetSysColorBrush(int i) { return (HBRUSH)(uintptr_t)(i + 1); }
BOOL PtInRect(const RECT* r, POINT p) { return p.x >= r->left && p.x < r->right && p.y >= r->top && p.y < r->bottom; }
BOOL SetRect(RECT* r, int a, int b, int c, int d) { *r = { a, b, c, d }; return TRUE; }
BOOL MessageBeep(UINT) { return TRUE; }
HWND SetFocus(HWND h) { return h; }
HWND SetCapture(HWND) { return nullptr; } // the compositor captures the mouse while a button is down
BOOL ReleaseCapture() { return TRUE; }
int wsprintfA(LPSTR out, LPCSTR fmt, ...) {
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    int n = br::format_to(out, 1024, fmt, ap);
    __builtin_va_end(ap);
    return n;
}

} // extern "C"
