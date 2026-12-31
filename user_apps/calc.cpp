// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

// Calculator. Plain Win32: it also builds and runs on real Windows.
#include <windows.h>

namespace {

constexpr int COLS = 4, ROWS = 5, CELL_W = 64, CELL_H = 48, TOP = 84;
constexpr const char* KEYS[ROWS * COLS] = {
    "C", "<-", "%", "/",   "7", "8", "9", "*",   "4", "5", "6", "-",   "1", "2", "3", "+",   "+/-", "0", ".", "=" };

// Fixed-point decimals keep everyday sums exact: 0.1 + 0.2 is 0.3.
constexpr LONGLONG SCALE = 100000000; // eight decimal places
constexpr LONGLONG LIMIT = 9000000000000000000LL;

char     g_entry[20] = "0";
LONGLONG g_left = 0;
char     g_op = 0;
bool     g_fresh = true, g_error = false;

LONGLONG parse(const char* s) {
    bool neg = *s == '-';
    if (neg) ++s;
    LONGLONG v = 0, frac = SCALE;
    bool dot = false;
    for (; *s; ++s) {
        if (*s == '.') { dot = true; continue; }
        if (dot) { frac /= 10; v += (*s - '0') * frac; }
        else v = v * 10 + (*s - '0') * SCALE;
    }
    return neg ? -v : v;
}

void show(LONGLONG v) {
    char t[32];
    int n = 0, out = 0;
    bool neg = v < 0;
    ULONGLONG u = neg ? 0 - (ULONGLONG)v : (ULONGLONG)v;
    ULONGLONG whole = u / SCALE, frac = u % SCALE;
    if (frac) {
        int digits = 8;
        while (frac % 10 == 0) { frac /= 10; --digits; }
        while (digits--) { t[n++] = (char)('0' + frac % 10); frac /= 10; }
        t[n++] = '.';
    }
    do { t[n++] = (char)('0' + whole % 10); whole /= 10; } while (whole);
    if (neg) t[n++] = '-';
    while (n && out < 24) g_entry[out < 19 ? out : 19] = t[--n], ++out;
    g_entry[out < 19 ? out : 19] = 0;
}

// a * b / c without overflow; returns false when the result does not fit.
bool mul_div(LONGLONG a, LONGLONG b, LONGLONG c, LONGLONG& out) {
    if (c == 0) return false;
    bool neg = (a < 0) != (b < 0);
    if (c < 0) neg = !neg;
    ULONGLONG x = a < 0 ? 0 - (ULONGLONG)a : (ULONGLONG)a, y = b < 0 ? 0 - (ULONGLONG)b : (ULONGLONG)b, z = c < 0 ? 0 - (ULONGLONG)c : (ULONGLONG)c;
    ULONGLONG q = 0, r = 0; // long multiplication, reducing by z as it goes
    for (int i = 63; i >= 0; --i) {
        if (q > LIMIT / 2) return false;
        q *= 2;
        bool carry = r >> 63;
        r *= 2;
        if (carry || r >= z) { r -= z; ++q; }
        if ((y >> i) & 1) {
            q += x / z;
            ULONGLONG add = x % z, before = r;
            r += add;
            if (r < before || r >= z) { r -= z; ++q; }
            if (q > (ULONGLONG)LIMIT) return false;
        }
    }
    if (r >= z - r) ++q; // round to nearest
    out = neg ? -(LONGLONG)q : (LONGLONG)q;
    return q <= (ULONGLONG)LIMIT;
}

bool apply() {
    LONGLONG b = parse(g_entry), r = b;
    bool ok = true;
    switch (g_op) {
        case '+': r = g_left + b; ok = r <= LIMIT && r >= -LIMIT; break;
        case '-': r = g_left - b; ok = r <= LIMIT && r >= -LIMIT; break;
        case '*': ok = mul_div(g_left, b, SCALE, r); break;
        case '/': ok = mul_div(g_left, SCALE, b, r); break;
        default: break;
    }
    ok = ok && r < 1000000000LL * SCALE * 10 && r > -1000000000LL * SCALE * 10;
    if (ok) { show(r); g_left = r; } else g_error = true;
    g_fresh = true;
    return ok;
}

void press(char k) {
    if (g_error && k != 'C') return;
    int n = lstrlenA(g_entry);
    if (k >= '0' && k <= '9') {
        if (g_fresh || (g_entry[0] == '0' && !g_entry[1])) { g_entry[0] = k; g_entry[1] = 0; g_fresh = false; return; }
        int whole = 0, frac = -1;
        for (const char* s = g_entry; *s; ++s) { if (*s == '.') frac = 0; else if (*s != '-') { if (frac >= 0) ++frac; else ++whole; } }
        if (frac >= 0 ? frac < 8 : whole < 9) { g_entry[n] = k; g_entry[n + 1] = 0; }
    } else if (k == '.') {
        if (g_fresh) { lstrcpyA(g_entry, "0."); g_fresh = false; return; }
        for (const char* s = g_entry; *s; ++s) if (*s == '.') return;
        g_entry[n] = '.'; g_entry[n + 1] = 0;
    } else if (k == 'C') { lstrcpyA(g_entry, "0"); g_left = 0; g_op = 0; g_fresh = true; g_error = false;
    } else if (k == 'B') { if (!g_fresh) { g_entry[n - 1] = 0; if (n < 2 || (n == 2 && g_entry[0] == '-')) lstrcpyA(g_entry, "0"); }
    } else if (k == 'N') { show(-parse(g_entry));
    } else if (k == '%') { LONGLONG r; if (mul_div(parse(g_entry), g_op == '+' || g_op == '-' ? g_left : SCALE, 100 * SCALE, r)) show(r); g_fresh = true;
    } else if (k == '=') { if (g_op) apply(); g_op = 0;
    } else { if (g_op && !g_fresh) { if (!apply()) return; } g_left = parse(g_entry); g_op = k; g_fresh = true; }
}

char key_code(int i) { const char* s = KEYS[i]; return s[0] == '<' ? 'B' : s[1] == '/' ? 'N' : s[0]; }

LRESULT CALLBACK proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            SetBkMode(dc, TRANSPARENT);
            RECT r = { 12, 12, COLS * CELL_W + 4, 68 };
            HBRUSH panel = CreateSolidBrush(RGB(30, 41, 59)), key = CreateSolidBrush(RGB(51, 65, 85)), accent = CreateSolidBrush(RGB(14, 116, 190));
            FillRect(dc, &r, panel);
            SetTextColor(dc, RGB(148, 163, 184));
            if (g_op) { char o[2] = { g_op, 0 }; TextOutA(dc, 20, 32, o, 1); }
            SetTextColor(dc, g_error ? RGB(252, 165, 165) : RGB(248, 250, 252));
            r.right -= 12;
            DrawTextA(dc, g_error ? "Not possible" : g_entry, -1, &r, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
            SetTextColor(dc, RGB(248, 250, 252));
            for (int i = 0; i < ROWS * COLS; ++i) {
                RECT k = { 10 + i % COLS * CELL_W, TOP + i / COLS * CELL_H, 10 + i % COLS * CELL_W + CELL_W - 6, TOP + i / COLS * CELL_H + CELL_H - 6 };
                FillRect(dc, &k, i % COLS == 3 ? accent : key);
                DrawTextA(dc, KEYS[i], -1, &k, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
            DeleteObject(panel); DeleteObject(key); DeleteObject(accent);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            int x = (SHORT)LOWORD(lp) - 10, y = (SHORT)HIWORD(lp) - TOP;
            if (x >= 0 && y >= 0 && x < COLS * CELL_W && y < ROWS * CELL_H) press(key_code(y / CELL_H * COLS + x / CELL_W));
            InvalidateRect(h, nullptr, TRUE);
            return 0;
        }
        case WM_CHAR: {
            char c = (char)wp;
            if (c == '\r') c = '=';
            else if (c == '\b') c = 'B';
            else if (c == 27 || c == 'c') c = 'C';
            for (const char* s = "0123456789.+-*/%=BC"; *s; ++s) if (*s == c) { press(c); InvalidateRect(h, nullptr, TRUE); }
            return 0;
        }
        case WM_DESTROY: PostQuitMessage(0); return 0;
        default: return DefWindowProcA(h, m, wp, lp);
    }
}

} // namespace

extern "C" void WinMainCRTStartup() {
    HBRUSH back = CreateSolidBrush(RGB(15, 23, 42));
    WNDCLASSA wc = {};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    wc.hbrBackground = back;
    wc.lpszClassName = "BriansCalc";
    RegisterClassA(&wc);
    DWORD style = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT r = { 0, 0, COLS * CELL_W + 14, TOP + ROWS * CELL_H + 6 };
    AdjustWindowRect(&r, style, FALSE);
    if (!CreateWindowExA(0, "BriansCalc", "Calculator", style | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr, wc.hInstance, nullptr)) ExitProcess(1);
    MSG msg;
    while (GetMessageA(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageA(&msg); }
    ExitProcess((UINT)msg.wParam);
}
