// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include <stddef.h>
#include <stdint.h>

extern "C" {
__declspec(dllimport) void __stdcall WriteConsoleText(const char* text);
__declspec(dllimport) uint64_t __stdcall GetSystemTicks();
[[noreturn]] __declspec(dllimport) void __stdcall ExitProcess(uint32_t exitCode);
}

static void append_str(char* dst, size_t& pos, const char* src) {
    for (size_t i = 0; src[i] != '\0' && pos < 240; ++i) {
        dst[pos++] = src[i];
    }
}

static void append_u64(char* dst, size_t& pos, uint64_t val) {
    char tmp[24];
    int idx = 0;
    if (val == 0) {
        if (pos < 240) dst[pos++] = '0';
        return;
    }
    while (val > 0 && idx < 23) {
        tmp[idx++] = static_cast<char>('0' + (val % 10));
        val /= 10;
    }
    while (idx > 0 && pos < 240) {
        dst[pos++] = tmp[--idx];
    }
}

extern "C" void mainCRTStartup() {
    WriteConsoleText("\n====================================================\n");
    WriteConsoleText("  [SYSINFO.EXE] Real Clang/LLD PE32+ x86_64 Binary!\n");
    WriteConsoleText("  Running in Ring-3 with its own CR3\n");
    WriteConsoleText("====================================================\n");

    uint64_t ticks = GetSystemTicks();
    char line[256];
    size_t pos = 0;
    append_str(line, pos, "Kernel PIT Timer Ticks (SYSCALL #2): ");
    append_u64(line, pos, ticks);
    append_str(line, pos, " ticks\n\n");
    line[pos] = '\0';

    WriteConsoleText(line);
    ExitProcess(0);
}
