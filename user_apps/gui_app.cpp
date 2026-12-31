// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

// System Monitor (GUIAPP.EXE): live memory and uptime, driven by a window timer.
#include <windows.h>

namespace {

constexpr int W = 440, H = 190, POINTS = 100;
int g_history[POINTS]; // memory in use, per mille
int g_count = 0;

void sample() {
    MEMORYSTATUSEX m;
    m.dwLength = sizeof(m);
    if (!GlobalMemoryStatusEx(&m) || !m.ullTotalPhys) return;
    if (g_count == POINTS) { for (int i = 1; i < POINTS; ++i) g_history[i - 1] = g_history[i]; --g_count; }
    g_history[g_count++] = (int)((m.ullTotalPhys - m.ullAvailPhys) * 1000 / m.ullTotalPhys);
}

void paint(HWND h) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    char s[96];
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(56, 182, 255));
    TextOutA(dc, 16, 12, "Ring-3 program, isolated address space", 38);
    MEMORYSTATUSEX m;
    m.dwLength = sizeof(m);
    GlobalMemoryStatusEx(&m);
    SetTextColor(dc, RGB(226, 232, 240));
    int n = wsprintfA(s, "Memory in use: %u of %u MiB", (UINT)((m.ullTotalPhys - m.ullAvailPhys) >> 20), (UINT)(m.ullTotalPhys >> 20));
    TextOutA(dc, 16, 36, s, n);
    UINT up = (UINT)(GetTickCount64() / 1000);
    n = wsprintfA(s, "Uptime: %u:%02u:%02u", up / 3600, up / 60 % 60, up % 60);
    TextOutA(dc, 16, 56, s, n);

    RECT box = { 16, 84, 16 + POINTS * 4, H - 14 };
    HBRUSH back = CreateSolidBrush(RGB(30, 41, 59)), bar = CreateSolidBrush(RGB(46, 196, 182));
    FillRect(dc, &box, back);
    int height = box.bottom - box.top;
    for (int i = 0; i < g_count; ++i) {
        RECT b = { box.left + i * 4, box.bottom - 1 - g_history[i] * (height - 1) / 1000, box.left + i * 4 + 3, box.bottom };
        FillRect(dc, &b, bar);
    }
    DeleteObject(back);
    DeleteObject(bar);
    EndPaint(h, &ps);
}

LRESULT CALLBACK proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
        case WM_CREATE: sample(); SetTimer(h, 1, 1000, nullptr); return 0;
        case WM_TIMER: sample(); InvalidateRect(h, nullptr, TRUE); return 0;
        case WM_PAINT: paint(h); return 0;
        case WM_DESTROY: KillTimer(h, 1); PostQuitMessage(0); return 0;
        default: return DefWindowProcA(h, m, wp, lp);
    }
}

} // namespace

extern "C" void WinMainCRTStartup() {
    WNDCLASSA wc = {};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(15, 23, 42));
    wc.lpszClassName = "BriansMonitor";
    RegisterClassA(&wc);
    DWORD style = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT r = { 0, 0, W, H };
    AdjustWindowRect(&r, style, FALSE);
    if (!CreateWindowExA(0, "BriansMonitor", "System Monitor", style | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr, wc.hInstance, nullptr)) ExitProcess(1);
    MSG msg;
    while (GetMessageA(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageA(&msg); }
    ExitProcess((UINT)msg.wParam);
}
