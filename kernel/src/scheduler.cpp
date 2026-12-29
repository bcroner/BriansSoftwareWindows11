// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "scheduler.hpp"
#include "pmm.hpp"
#include "vmm.hpp"
#include "keyboard.hpp"
extern "C" volatile uint64_t g_kernel_syscall_rsp;

namespace {

constexpr size_t MAX_TASKS = 12;
constexpr size_t STACK_SIZE = 8192;

// Matches exact push/pop order in interrupts.S + CPU hardware iretq frame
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
    char name[32];
    uint64_t rsp;
    uint64_t cr3Phys;
    uint8_t* kernelStackBase;
    BriansKernel::AddressSpace* procSpace;
    void* ownedPages[36];
    size_t ownedPageCount;
    uint64_t cpuTicks;
    bool isUserMode;
    bool active;
};

Task     g_tasks[MAX_TASKS];
size_t   g_taskCount = 0;
size_t   g_currentIdx = 0;
uint64_t g_preemptCount = 0;
bool     g_schedulerReady = false;

volatile uint64_t g_workerACycles = 0;
volatile uint64_t g_workerBCycles = 0;

void copy_name(char dst[32], const char* src) {
    size_t i = 0;
    while (src && src[i] != '\0' && i < 31) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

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

    if (g_tasks[g_currentIdx].active) {
        g_tasks[g_currentIdx].rsp = currentRsp;
        g_tasks[g_currentIdx].cpuTicks++;
    }

    size_t next = g_currentIdx;
    for (size_t i = 1; i <= g_taskCount; ++i) {
        size_t cand = (g_currentIdx + i) % g_taskCount;
        if (g_tasks[cand].active) {
            next = cand;
            break;
        }
    }

    if (next != g_currentIdx) {
        uint64_t prevCr3 = g_tasks[g_currentIdx].cr3Phys;
        uint64_t nextCr3 = g_tasks[next].cr3Phys;
        g_currentIdx = next;
        ++g_preemptCount;
        if (g_tasks[next].kernelStackBase != nullptr) {
            g_kernel_syscall_rsp = reinterpret_cast<uint64_t>(g_tasks[next].kernelStackBase + STACK_SIZE);
        }
        if (nextCr3 != 0 && nextCr3 != prevCr3) {
            BriansKernel::vmm_switch_cr3(nextCr3);
        }
    }

    return g_tasks[g_currentIdx].rsp;
}

namespace BriansKernel {

void scheduler_init() {
    for (size_t i = 0; i < MAX_TASKS; ++i) {
        g_tasks[i] = Task{};
    }

    g_tasks[0].pid = 0;
    copy_name(g_tasks[0].name, "kernel_desktop");
    g_tasks[0].cr3Phys = vmm_get_kernel_cr3();
    g_tasks[0].isUserMode = false;
    g_tasks[0].active = true;

    g_taskCount = 1;
    g_currentIdx = 0;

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
    *frame = InterruptTrapFrame{};

    frame->intNo  = 32;
    frame->rip    = reinterpret_cast<uint64_t>(entryPoint);
    frame->cs     = 0x08;     // Ring-0 64-bit Kernel Code Segment
    frame->rflags = 0x202;    // IF=1
    frame->rsp    = stackTop;
    frame->ss     = 0x10;     // Ring-0 Kernel Data Segment

    size_t slot = g_taskCount++;
    g_tasks[slot] = Task{};
    g_tasks[slot].pid = static_cast<uint32_t>(slot);
    copy_name(g_tasks[slot].name, name);
    g_tasks[slot].rsp = frameAddr;
    g_tasks[slot].cr3Phys = vmm_get_kernel_cr3();
    g_tasks[slot].kernelStackBase = stack;
    g_tasks[slot].isUserMode = false;
    g_tasks[slot].active = true;
}

uint32_t scheduler_spawn_ring3(const char* name, uint64_t entryRip, uint64_t userRsp,
                               AddressSpace* procSpace, void** ownedPages, size_t ownedPageCount) {
    asm volatile("cli");

    size_t slot = MAX_TASKS;
    for (size_t i = 1; i < g_taskCount; ++i) {
        if (!g_tasks[i].active && g_tasks[i].isUserMode) {
            slot = i;
            break;
        }
    }
    if (slot == MAX_TASKS) {
        if (g_taskCount >= MAX_TASKS) {
            asm volatile("sti");
            return 0;
        }
        slot = g_taskCount++;
    }

    auto* kstack = static_cast<uint8_t*>(kmalloc(STACK_SIZE));
    if (!kstack) {
        asm volatile("sti");
        return 0;
    }

    uint64_t kstackTop = reinterpret_cast<uint64_t>(kstack + STACK_SIZE);
    uint64_t frameAddr = kstackTop - sizeof(InterruptTrapFrame);
    auto* frame = reinterpret_cast<InterruptTrapFrame*>(frameAddr);
    *frame = InterruptTrapFrame{};

    frame->intNo  = 32;
    frame->rip    = entryRip;
    frame->cs     = 0x1B;    // Ring-3 64-bit User Code Segment (0x18 | RPL=3)
    frame->rflags = 0x202;   // IF=1 (Preemptible by PIT IRQ0!)
    frame->rsp    = userRsp;
    frame->ss     = 0x23;    // Ring-3 User Data Segment (0x20 | RPL=3)

    g_tasks[slot] = Task{};
    g_tasks[slot].pid = static_cast<uint32_t>(slot);
    copy_name(g_tasks[slot].name, name);
    g_tasks[slot].rsp = frameAddr;
    g_tasks[slot].cr3Phys = procSpace->pml4Phys;
    g_tasks[slot].kernelStackBase = kstack;
    g_tasks[slot].procSpace = procSpace;
    g_tasks[slot].ownedPageCount = (ownedPageCount < 36) ? ownedPageCount : 36;
    for (size_t p = 0; p < g_tasks[slot].ownedPageCount; ++p) {
        g_tasks[slot].ownedPages[p] = ownedPages[p];
    }
    g_tasks[slot].isUserMode = true;
    g_tasks[slot].active = true;

    uint32_t pid = g_tasks[slot].pid;
    asm volatile("sti");
    return pid;
}

void scheduler_exit_current_ring3() {
    asm volatile("cli");
    Task& cur = g_tasks[g_currentIdx];
    if (cur.isUserMode && cur.active) {
        cur.active = false;
        vmm_switch_cr3(vmm_get_kernel_cr3());
        for (size_t p = 0; p < cur.ownedPageCount; ++p) {
            if (cur.ownedPages[p]) pmm_free_page(cur.ownedPages[p]);
        }
        if (cur.procSpace) {
            vmm_destroy_process_space(cur.procSpace);
            cur.procSpace = nullptr;
        }
    }
    asm volatile("sti");
    while (true) {
        asm volatile("hlt");
    }
}

void scheduler_yield() {
    asm volatile("hlt");
}

void scheduler_on_timer_tick() {}

uint64_t scheduler_get_preempt_count() {
    return g_preemptCount;
}

void scheduler_set_current_cr3(uint64_t cr3Phys) {
    g_tasks[g_currentIdx].cr3Phys = cr3Phys;
}

void scheduler_print_tasks() {
    console_print("Preemptive Ring-0/Ring-3 Scheduler (CR3 + IRQ0) | Switches: ");
    print_u64(g_preemptCount);
    console_putchar('\n');

    for (size_t i = 0; i < g_taskCount; ++i) {
        if (!g_tasks[i].active) continue;
        console_print("  PID ");
        print_u64(g_tasks[i].pid);
        console_print(g_tasks[i].isUserMode ? " [Ring-3 CR3] " : " [Ring-0]     ");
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
