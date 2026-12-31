// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "brians_win32.h"
#include <cstdio>
#include <cstring>

LRESULT WindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
        case WM_PAINT:
            std::printf("[Win32 App] WM_PAINT received!\n");
            PostMessageA(hwnd, WM_CLOSE, 0, 0); // this demonstration closes itself after painting once
            return 0;
        case WM_DESTROY:
            std::printf("[Win32 App] WM_DESTROY received -> calling PostQuitMessage(0)\n");
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcA(hwnd, uMsg, wParam, lParam);
}

int main() {
    SYSTEM_INFO sysInfo;
    GetSystemInfo(&sysInfo);
    std::printf("Win32 Compatibility Layer Test | CPUs: %u | Page Size: %u\n",
                sysInfo.dwNumberOfProcessors, sysInfo.dwPageSize);

    // Test VirtualAlloc & CreateFileA
    void* mem = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    std::snprintf(static_cast<char*>(mem), 4096, "Written via clean-room Win32 WriteFile API!\n");

    HANDLE hFile = CreateFileA("win32_test_output.txt", GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD written = 0;
    WriteFile(hFile, mem, static_cast<DWORD>(std::strlen(static_cast<char*>(mem))), &written, nullptr);
    CloseHandle(hFile);
    VirtualFree(mem, 0, MEM_RELEASE);
    DeleteFileA("win32_test_output.txt");

    // Test User32 Window & Message Loop
    WNDCLASSEXA wc{};
    wc.cbSize = sizeof(WNDCLASSEXA);
    wc.lpfnWndProc = WindowProc;
    wc.lpszClassName = "BriansWin32SampleClass";
    RegisterClassExA(&wc);

    HWND hwnd = CreateWindowExA(0, "BriansWin32SampleClass", "Hello from Win32 API on BriansOS",
                                WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 800, 600,
                                nullptr, nullptr, nullptr, nullptr);

    MessageBoxA(hwnd, "Win32 subsystem initialized under GNU AGPLv3.", "BriansSoftwareWindows11", MB_OK | MB_ICONINFORMATION);
    ShowWindow(hwnd, SW_SHOW);

    MSG msg{};
    while (GetMessageA(&msg, nullptr, 0, 0) > 0) {
        DispatchMessageA(&msg);
    }

    return 0;
}
