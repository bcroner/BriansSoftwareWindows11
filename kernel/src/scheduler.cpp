// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "scheduler.hpp"
#include "pmm.hpp"
#include "keyboard.hpp"

extern "C" void switch_task_context(uint64_t* old_rsp, uint64_t new_rsp);

namespace {

BriansKernel::TaskControlBlock* g_currentTask = nullptr;
BriansKernel::TaskControlBlock* g_taskListHead = nullptr;
uint32_t g_nextPid = 1;
bool g_schedulerReady = false;

void str_copy(char* dst, const char* src, size_t maxLen) {
    size_t i = 0;
    while (i + 1 < maxLen && src[i] != '\0') {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

void print_u64(uint64_t val) {
    char buf[24];
    int idx = 0;
    if (val == 0) {
        BriansKernel::console_putchar('0');
        return;
    }
    while (val > 0 && idx < 23) {
        buf[idx++] = static_cast<char>('0' + (val % 10));
        val /= 10;
    }
    while (idx > 0) {
        BriansKernel::console_putchar(buf[--idx]);
    }
}

void system_idle_worker() {
    while (true) {
        BriansKernel::scheduler_yield();
        asm volatile("hlt");
    }
}

} // namespace

namespace BriansKernel {

void scheduler_init() {
    auto* bootTask = static_cast<TaskControlBlock*>(kmalloc(sizeof(TaskControlBlock)));
    if (!bootTask) return;

    bootTask->pid = g_nextPid++;
    str_copy(bootTask->name, "SystemShell (Kernel)", sizeof(bootTask->name));
    bootTask->rsp = 0;
    bootTask->ticksRun = 0;
    bootTask->active = true;
    bootTask->next = bootTask;

    g_currentTask = bootTask;
    g_taskListHead = bootTask;
    g_schedulerReady = true;

    scheduler_spawn("IdleWorker.sys", system_idle_worker);
}

void scheduler_spawn(const char* name, void (*entryPoint)()) {
    if (!g_schedulerReady || !entryPoint) return;

    auto* tcb = static_cast<TaskControlBlock*>(kmalloc(sizeof(TaskControlBlock)));
    auto* stackBase = static_cast<uint8_t*>(kmalloc(8192));
    if (!tcb || !stackBase) return;

    tcb->pid = g_nextPid++;
    str_copy(tcb->name, name, sizeof(tcb->name));
    tcb->ticksRun = 0;
    tcb->active = true;

    uint64_t* sp = reinterpret_cast<uint64_t*>(stackBase + 8192);
    *(--sp) = reinterpret_cast<uint64_t>(entryPoint);
    *(--sp) = 0; // rbp
    *(--sp) = 0; // rbx
    *(--sp) = 0; // r12
    *(--sp) = 0; // r13
    *(--sp) = 0; // r14
    *(--sp) = 0; // r15
    tcb->rsp = reinterpret_cast<uint64_t>(sp);

    tcb->next = g_taskListHead->next;
    g_taskListHead->next = tcb;
}

void scheduler_yield() {
    if (!g_schedulerReady || !g_currentTask || g_currentTask->next == g_currentTask) return;

    TaskControlBlock* prev = g_currentTask;
    TaskControlBlock* next = g_currentTask->next;
    g_currentTask = next;

    switch_task_context(&prev->rsp, next->rsp);
}

void scheduler_on_timer_tick() {
    if (!g_schedulerReady || !g_currentTask) return;
    g_currentTask->ticksRun++;
}

void scheduler_print_tasks() {
    if (!g_taskListHead) return;
    console_print("PID   STATE     CPU_TICKS   PROCESS NAME\n");
    console_print("-------------------------------------------------\n");
    TaskControlBlock* curr = g_taskListHead;
    do {
        print_u64(curr->pid);
        console_print("     RUNNING   ");
        print_u64(curr->ticksRun);
        console_print("          ");
        console_print(curr->name);
        console_putchar('\n');
        curr = curr->next;
    } while (curr && curr != g_taskListHead);
}

} // namespace BriansKernel
