// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include <stdint.h>

extern "C" {
__declspec(dllimport) void __stdcall WriteConsoleText(const char* text);
__declspec(dllimport) uint64_t __stdcall GetSystemTicks();
__declspec(dllimport) uint32_t __stdcall CreateUserWindow(const char* title, uint32_t width, uint32_t height);
__declspec(dllimport) void __stdcall DrawWindowText(uint32_t hwnd, uint32_t x, uint32_t y, const char* text, uint32_t fgColor);
__declspec(dllimport) void __stdcall FillWindowRect(uint32_t hwnd, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color);
__declspec(dllimport) void __stdcall SleepTicks(uint32_t ticks);
[[noreturn]] __declspec(dllimport) void __stdcall ExitProcess(uint32_t exitCode);
}

static void format_ticks(char* out, uint64_t ticks) {
    const char* prefix = "Live Kernel Ticks: ";
    size_t p = 0;
    while (prefix[p] != '\0') { out[p] = prefix[p]; ++p; }

    char tmp[24];
    int idx = 0;
    if (ticks == 0) {
        out[p++] = '0';
    } else {
        while (ticks > 0 && idx < 23) {
            tmp[idx++] = static_cast<char>('0' + (ticks % 10));
            ticks /= 10;
        }
        while (idx > 0) out[p++] = tmp[--idx];
    }
    out[p++] = ' ';
    out[p++] = ' ';
    out[p] = '\0';
}

extern "C" void mainCRTStartup() {
    WriteConsoleText("\n[GUIAPP.EXE] Opening native Ring-3 compositor window...\n");

    uint32_t hwnd = CreateUserWindow("GUIAPP.EXE - Ring-3 Win32 Monitor", 420, 210);
    if (hwnd == 0) {
        WriteConsoleText("[GUIAPP.EXE] Failed to create window.\n");
        ExitProcess(1);
    }

    DrawWindowText(hwnd, 8, 8,  "Executing in Isolated CR3 (CPL=3)", 0xFF38B6FF);
    DrawWindowText(hwnd, 8, 32, "PE32+ Binary Loaded from FAT32 D:\\", 0xFF94A3B8);

    // Animated progress bar & live PIT timer counter inside the Ring-3 window
    for (uint32_t frame = 0; frame <= 10; ++frame) {
        char tickStr[64];
        format_ticks(tickStr, GetSystemTicks());
        DrawWindowText(hwnd, 8, 64, tickStr, 0xFF2EC4B6);

        FillWindowRect(hwnd, 8, 96, 360, 22, 0xFF1E293B);
        FillWindowRect(hwnd, 10, 98, frame * 35 + 6, 18, 0xFF38B6FF);
        SleepTicks(25); // 250ms per frame
    }

    DrawWindowText(hwnd, 8, 130, "Status: Render Complete (Exit 0)", 0xFFFBBF24);
    WriteConsoleText("[GUIAPP.EXE] GUI render complete!\n");
    ExitProcess(0);
}
