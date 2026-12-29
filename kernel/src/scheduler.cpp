// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "scheduler.hpp"
#include "pmm.hpp"
#include "keyboard.hpp"

namespace {

constexpr size_t MAX_TASKS = 8;
constexpr size_t STACK_SIZE = 8192;

// Matches exact push/pop order in irq0_stub + CPU hardware iretq frame
struct [[gnu::packed]] InterruptTrapFrame {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t intNo;
    uint64_t errCode;
    uint64_t rip;
    uint64_t cs;
    uint64_t rflags;
    uint64_t rsp;
    uint64_t ss;
};

struct Task {
    uint32_t pid;
    const char* name;
    uint64_t rsp;
    uint8_t* stackBase;
    uint64_t cpuTicks;
    bool active;
};

Task     g_tasks[MAX_TASKS];
size_t   g_taskCount = 0;
size_t   g_currentIdx = 0;
uint64_t g_preemptCount = 0;
bool     g_schedulerReady = false;

volatile uint64_t g_workerACycles = 0;
volatile uint64_t g_workerBCycles = 0;

// Uncooperative CPU-bound worker threads (no yield() calls — preempted purely by IRQ0!)
void preemptive_worker_a() {
    while (true) {
        g_workerACycles = g_workerACycles + 1;
        asm volatile("pause");
    }
}

void preemptive_worker_b() {
    while (true) {
        g_workerBCycles = g_workerBCycles + 1;
        asm volatile("pause");
    }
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
    while (idx > 0) BriansKernel::console_putchar(buf[--idx]);
}

} // namespace

extern "C" uint64_t scheduler_preempt_irq0(uint64_t currentRsp) {
    if (!g_schedulerReady || g_taskCount <= 1) {
        return currentRsp;
    }

    // Save current task's interrupted RSP
    g_tasks[g_currentIdx].rsp = currentRsp;
    g_tasks[g_currentIdx].cpuTicks++;

    // Round-robin pick next active task
    size_t next = (g_currentIdx + 1) % g_taskCount;
    for (size_t i = 0; i < g_taskCount; ++i) {
        if (g_tasks[next].active) break;
        next = (next + 1) % g_taskCount;
    }

    if (next != g_currentIdx) {
        g_currentIdx = next;
        ++g_preemptCount;
    }

    return g_tasks[g_currentIdx].rsp;
}

namespace BriansKernel {

void scheduler_init() {
    for (size_t i = 0; i < MAX_TASKS; ++i) {
        g_tasks[i] = {0, "", 0, nullptr, 0, false};
    }

    // PID 0: Main Kernel Idle & Desktop Shell Thread
    g_tasks[0] = {0, "kernel_desktop", 0, nullptr, 0, true};
    g_taskCount = 1;
    g_currentIdx = 0;

    // Spawn two uncooperative CPU-bound worker threads preempted purely by IRQ0
    scheduler_spawn("preempt_worker_a", preemptive_worker_a);
    scheduler_spawn("preempt_worker_b", preemptive_worker_b);

    g_schedulerReady = true;
}

void scheduler_spawn(const char* name, void (*entryPoint)()) {
    if (g_taskCount >= MAX_TASKS) return;

    auto* stack = static_cast<uint8_t*>(kmalloc(STACK_SIZE));
    if (!stack) return;

    uint64_t stackTop = reinterpret_cast<uint64_t>(stack + STACK_SIZE);
    uint64_t frameAddr = stackTop - sizeof(InterruptTrapFrame);
    auto* frame = reinterpret_cast<InterruptTrapFrame*>(frameAddr);

    frame->r15 = 0; frame->r14 = 0; frame->r13 = 0; frame->r12 = 0;
    frame->r11 = 0; frame->r10 = 0; frame->r9  = 0; frame->r8  = 0;
    frame->rbp = 0; frame->rdi = 0; frame->rsi = 0; frame->rdx = 0;
    frame->rcx = 0; frame->rbx = 0; frame->rax = 0;

    frame->intNo = 32; frame->errCode = 0;
    frame->rip    = reinterpret_cast<uint64_t>(entryPoint);
    frame->cs     = 0x08;     // Ring-0 64-bit Kernel Code Segment
    frame->rflags = 0x202;    // IF=1 (Interrupts Enabled) + Reserved bit 1
    frame->rsp    = stackTop; // Thread stack pointer on iretq
    frame->ss     = 0x10;     // Ring-0 Kernel Data Segment

    uint32_t pid = static_cast<uint32_t>(g_taskCount);
    g_tasks[g_taskCount] = {pid, name, frameAddr, stack, 0, true};
    ++g_taskCount;
}

void scheduler_yield() {
    // Hardware PIT IRQ0 drives preemption automatically; yield simply waits for next interrupt
    asm volatile("hlt");
}

void scheduler_on_timer_tick() {
    // Tick accounting handled inside scheduler_preempt_irq0
}

uint64_t scheduler_get_preempt_count() {
    return g_preemptCount;
}

void scheduler_print_tasks() {
    console_print("Preemptive Scheduler (IRQ0 100Hz) | Context Switches: ");
    print_u64(g_preemptCount);
    console_putchar('\n');

    for (size_t i = 0; i < g_taskCount; ++i) {
        if (!g_tasks[i].active) continue;
        console_print("  PID ");
        print_u64(g_tasks[i].pid);
        console_print(" | ");
        console_print(g_tasks[i].name);
        console_print(" | Ticks: ");
        print_u64(g_tasks[i].cpuTicks);
        if (i == 1) {
            console_print(" | Cycles: ");
            print_u64(g_workerACycles);
        } else if (i == 2) {
            console_print(" | Cycles: ");
            print_u64(g_workerBCycles);
        }
        console_putchar('\n');
    }
}

} // namespace BriansKernel
