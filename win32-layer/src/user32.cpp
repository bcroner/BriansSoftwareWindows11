// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "brians_win32.h"
#include <cstdio>
#include <string>
#include <unordered_map>
#include <queue>

namespace {
struct WindowObject {
    std::string className;
    std::string title;
    int x, y, width, height;
    WNDPROC proc;
    bool visible;
};

std::unordered_map<std::string, WNDCLASSEXA> g_classes;
std::queue<MSG> g_msgQueue;
WORD g_nextAtom = 1;
} // namespace

extern "C" {

int Brians_MessageBoxA(HWND hWnd, LPCSTR lpText, LPCSTR lpCaption, UINT uType) {
    (void)hWnd;
    (void)uType;
    std::printf("\n[Win32 MessageBoxA] %s: %s\n",
                lpCaption ? lpCaption : "Message",
                lpText ? lpText : "");
    return IDOK;
}

WORD Brians_RegisterClassExA(const WNDCLASSEXA* lpwcx) {
    if (!lpwcx || !lpwcx->lpszClassName) {
        Brians_SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    g_classes[lpwcx->lpszClassName] = *lpwcx;
    return g_nextAtom++;
}

HWND Brians_CreateWindowExA(DWORD dwExStyle, LPCSTR lpClassName, LPCSTR lpWindowName,
                             DWORD dwStyle, int X, int Y, int nWidth, int nHeight,
                             HWND hWndParent, HMENU hMenu, HINSTANCE hInstance, LPVOID lpParam) {
    (void)dwExStyle;
    (void)dwStyle;
    (void)hWndParent;
    (void)hMenu;
    (void)hInstance;
    (void)lpParam;

    if (!lpClassName || g_classes.find(lpClassName) == g_classes.end()) {
        Brians_SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }

    auto* win = new WindowObject{
        lpClassName,
        lpWindowName ? lpWindowName : "",
        X, Y, nWidth, nHeight,
        g_classes[lpClassName].lpfnWndProc,
        false
    };

    std::printf("[Win32 CreateWindowExA] Created '%s' (%dx%d)\n", win->title.c_str(), nWidth, nHeight);
    return static_cast<HWND>(win);
}

BOOL Brians_ShowWindow(HWND hWnd, int nCmdShow) {
    if (!hWnd) return FALSE;
    auto* win = static_cast<WindowObject*>(hWnd);
    win->visible = (nCmdShow != 0);
    std::printf("[Win32 ShowWindow] '%s' visible=%d\n", win->title.c_str(), win->visible ? 1 : 0);

    // Queue an initial paint followed by close/quit for headless verification
    g_msgQueue.push(MSG{hWnd, WM_PAINT, 0, 0, static_cast<DWORD>(Brians_GetTickCount64()), {0, 0}});
    g_msgQueue.push(MSG{hWnd, WM_DESTROY, 0, 0, static_cast<DWORD>(Brians_GetTickCount64()), {0, 0}});
    return TRUE;
}

BOOL Brians_GetMessageA(LPMSG lpMsg, HWND hWnd, UINT wMsgFilterMin, UINT wMsgFilterMax) {
    (void)hWnd;
    (void)wMsgFilterMin;
    (void)wMsgFilterMax;
    if (!lpMsg || g_msgQueue.empty()) return FALSE;

    *lpMsg = g_msgQueue.front();
    g_msgQueue.pop();
    return (lpMsg->message != WM_QUIT) ? TRUE : FALSE;
}

LRESULT Brians_DispatchMessageA(const MSG* lpMsg) {
    if (!lpMsg || !lpMsg->hwnd) return 0;
    auto* win = static_cast<WindowObject*>(lpMsg->hwnd);
    if (win->proc) {
        return win->proc(lpMsg->hwnd, lpMsg->message, lpMsg->wParam, lpMsg->lParam);
    }
    return 0;
}

void Brians_PostQuitMessage(int nExitCode) {
    g_msgQueue.push(MSG{nullptr, WM_QUIT, static_cast<WPARAM>(nExitCode), 0, 0, {0, 0}});
}

LRESULT Brians_DefWindowProcA(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam) {
    (void)hWnd;
    (void)Msg;
    (void)wParam;
    (void)lParam;
    return 0;
}

} // extern "C"
