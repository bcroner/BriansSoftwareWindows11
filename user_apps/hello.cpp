// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

// The smallest Win32 console program: it also runs unchanged on real Windows.
#include <windows.h>

extern "C" void mainCRTStartup() {
    const char text[] = "Hello from a Win32 program in Ring-3!\r\n";
    DWORD written = 0;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, sizeof(text) - 1, &written, nullptr);
    ExitProcess(0);
}
