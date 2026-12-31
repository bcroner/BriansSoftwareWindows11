// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include <stdint.h>

extern "C" {
__declspec(dllimport) void __stdcall WriteConsoleText(const char* text);
[[noreturn]] __declspec(dllimport) void __stdcall ExitProcess(uint32_t exitCode);
}

extern "C" void mainCRTStartup() {
    WriteConsoleText("\n[WORKER.EXE PID Ring-3] Started preemptive background execution!\n");
    for (int step = 1; step <= 3; ++step) {
        for (volatile uint64_t spin = 0; spin < 12000000ULL; spin = spin + 1) {
            asm volatile("pause");
        }
        if (step == 1) WriteConsoleText("[WORKER.EXE] Checkpoint 1/3 (preempted by IRQ0 PIT!)\n");
        if (step == 2) WriteConsoleText("[WORKER.EXE] Checkpoint 2/3 (isolated CR3 active!)\n");
        if (step == 3) WriteConsoleText("[WORKER.EXE] Checkpoint 3/3 complete -> calling ExitProcess(0)!\n");
    }
    ExitProcess(0);
}
