// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "brians_win32.h"
#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>

// Headless USER32: windows exist, receive messages and run their window
// procedures, but nothing is drawn. The bare-metal system has the visual one.
namespace {

struct WindowObject {
    std::string title;
    WNDPROC proc;
    bool visible;
};

std::mutex g_lock; // never held while a window procedure runs
std::condition_variable g_posted;
std::unordered_map<std::string, WNDPROC> g_classes;
std::unordered_map<uintptr_t, WindowObject> g_windows;
std::deque<MSG> g_queue;
bool g_quit = false;
int g_quitCode = 0;
uintptr_t g_nextWindow = 0x10010;
WORD g_nextAtom = 0xC000;

MSG make_message(HWND h, UINT m, WPARAM w, LPARAM l) {
    return MSG{h, m, w, l, static_cast<DWORD>(Brians_GetTickCount64()), {0, 0}};
}

WNDPROC find_proc(HWND h) {
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_windows.find(reinterpret_cast<uintptr_t>(h));
    return it == g_windows.end() ? nullptr : it->second.proc;
}

} // namespace

extern "C" {

int Brians_MessageBoxA(HWND hWnd, LPCSTR lpText, LPCSTR lpCaption, UINT uType) {
    (void)hWnd;
    (void)uType;
    std::printf("\n[Win32 MessageBoxA] %s: %s\n", lpCaption ? lpCaption : "Message", lpText ? lpText : "");
    return IDOK;
}

WORD Brians_RegisterClassExA(const WNDCLASSEXA* lpwcx) {
    if (!lpwcx || !lpwcx->lpszClassName || !lpwcx->lpfnWndProc || lpwcx->cbSize != sizeof(WNDCLASSEXA)) {
        Brians_SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    std::lock_guard<std::mutex> lock(g_lock);
    if (!g_classes.emplace(lpwcx->lpszClassName, lpwcx->lpfnWndProc).second) {
        Brians_SetLastError(ERROR_ALREADY_EXISTS);
        return 0;
    }
    return g_nextAtom++;
}

HWND Brians_CreateWindowExA(DWORD dwExStyle, LPCSTR lpClassName, LPCSTR lpWindowName,
                            DWORD dwStyle, int X, int Y, int nWidth, int nHeight,
                            HWND hWndParent, HMENU hMenu, HINSTANCE hInstance, LPVOID lpParam) {
    (void)dwExStyle; (void)dwStyle; (void)X; (void)Y; (void)hWndParent; (void)hMenu; (void)hInstance;
    HWND hwnd = nullptr;
    WNDPROC proc = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        auto cls = lpClassName ? g_classes.find(lpClassName) : g_classes.end();
        if (cls != g_classes.end()) {
            proc = cls->second;
            hwnd = reinterpret_cast<HWND>(g_nextWindow);
            g_windows[g_nextWindow] = WindowObject{lpWindowName ? lpWindowName : "", proc, false};
            g_nextWindow += 2;
        }
    }
    if (!hwnd) {
        Brians_SetLastError(ERROR_CANNOT_FIND_WND_CLASS);
        return nullptr;
    }
    std::printf("[Win32 CreateWindowExA] Created '%s' (%dx%d)\n", lpWindowName ? lpWindowName : "", nWidth, nHeight);
    if (proc(hwnd, WM_CREATE, 0, reinterpret_cast<LPARAM>(lpParam)) == -1) {
        Brians_DestroyWindow(hwnd);
        return nullptr;
    }
    return hwnd;
}

BOOL Brians_DestroyWindow(HWND hWnd) {
    WNDPROC proc = find_proc(hWnd);
    if (!proc) {
        Brians_SetLastError(ERROR_INVALID_WINDOW_HANDLE);
        return FALSE;
    }
    proc(hWnd, WM_DESTROY, 0, 0);
    std::lock_guard<std::mutex> lock(g_lock);
    g_windows.erase(reinterpret_cast<uintptr_t>(hWnd));
    g_queue.erase(std::remove_if(g_queue.begin(), g_queue.end(), [&](const MSG& m) { return m.hwnd == hWnd; }), g_queue.end());
    return TRUE;
}

BOOL Brians_ShowWindow(HWND hWnd, int nCmdShow) {
    bool show = nCmdShow != SW_HIDE, was;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        auto it = g_windows.find(reinterpret_cast<uintptr_t>(hWnd));
        if (it == g_windows.end()) return FALSE;
        was = it->second.visible;
        it->second.visible = show;
        std::printf("[Win32 ShowWindow] '%s' visible=%d\n", it->second.title.c_str(), show ? 1 : 0);
    }
    if (show != was) {
        Brians_SendMessageA(hWnd, WM_SHOWWINDOW, show, 0);
        if (show) Brians_PostMessageA(hWnd, WM_PAINT, 0, 0);
    }
    return was;
}

BOOL Brians_UpdateWindow(HWND hWnd) {
    if (!find_proc(hWnd)) return FALSE;
    Brians_SendMessageA(hWnd, WM_PAINT, 0, 0);
    return TRUE;
}

BOOL Brians_PostMessageA(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam) {
    {
        std::lock_guard<std::mutex> lock(g_lock);
        if (hWnd && !g_windows.count(reinterpret_cast<uintptr_t>(hWnd))) {
            Brians_SetLastError(ERROR_INVALID_WINDOW_HANDLE);
            return FALSE;
        }
        g_queue.push_back(make_message(hWnd, Msg, wParam, lParam));
    }
    g_posted.notify_all();
    return TRUE;
}

LRESULT Brians_SendMessageA(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam) {
    WNDPROC proc = find_proc(hWnd);
    return proc ? proc(hWnd, Msg, wParam, lParam) : 0;
}

// Blocks until a message arrives, as on Windows. Any thread may post one.
BOOL Brians_GetMessageA(LPMSG lpMsg, HWND hWnd, UINT wMsgFilterMin, UINT wMsgFilterMax) {
    if (!lpMsg) {
        Brians_SetLastError(ERROR_INVALID_PARAMETER);
        return -1;
    }
    std::unique_lock<std::mutex> lock(g_lock);
    for (;;) {
        for (auto it = g_queue.begin(); it != g_queue.end(); ++it) {
            bool inRange = (!wMsgFilterMin && !wMsgFilterMax) || (it->message >= wMsgFilterMin && it->message <= wMsgFilterMax);
            if ((hWnd && it->hwnd != hWnd) || !inRange) continue;
            *lpMsg = *it;
            g_queue.erase(it);
            return TRUE;
        }
        if (g_quit) { // reported only once everything posted earlier was delivered
            g_quit = false;
            *lpMsg = make_message(nullptr, WM_QUIT, static_cast<WPARAM>(g_quitCode), 0);
            return FALSE;
        }
        g_posted.wait(lock);
    }
}

LRESULT Brians_DispatchMessageA(const MSG* lpMsg) {
    return lpMsg ? Brians_SendMessageA(lpMsg->hwnd, lpMsg->message, lpMsg->wParam, lpMsg->lParam) : 0;
}

void Brians_PostQuitMessage(int nExitCode) {
    {
        std::lock_guard<std::mutex> lock(g_lock);
        g_quit = true;
        g_quitCode = nExitCode;
    }
    g_posted.notify_all();
}

LRESULT Brians_DefWindowProcA(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam) {
    (void)wParam;
    (void)lParam;
    if (Msg == WM_CLOSE) Brians_DestroyWindow(hWnd);
    return 0;
}

} // extern "C"
