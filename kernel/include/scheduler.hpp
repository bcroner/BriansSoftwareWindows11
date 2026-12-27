// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stdint.h>

namespace BriansKernel {

struct TaskControlBlock {
    uint32_t pid;
    char     name[32];
    uint64_t rsp;
    uint64_t ticksRun;
    bool     active;
    TaskControlBlock* next;
};

void scheduler_init();
void scheduler_spawn(const char* name, void (*entryPoint)());
void scheduler_yield();
void scheduler_on_timer_tick();
void scheduler_print_tasks();

} // namespace BriansKernel
