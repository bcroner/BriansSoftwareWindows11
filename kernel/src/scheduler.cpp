// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "scheduler.hpp"
#include "brians_abi.hpp"
#include "compositor.hpp"
#include "kutil.hpp"
#include "pmm.hpp"
#include "process.hpp"
#include "usermode.hpp"
#include "idt.hpp"

namespace {

using namespace BriansKernel;

constexpr size_t MAX_TASKS = 32;
constexpr size_t KSTACK_SIZE = 32768;

enum class State : uint8_t { Free, Ready, Sleeping, Zombie };

struct Task {
    alignas(16) uint8_t fpu[512];
    uint32_t pid;
    char     name[32];
    State    state;
    bool     detached;    // nobody will wait for it: reap automatically
    bool     killPending;
    uint32_t exitCode;
    uint64_t rsp;
    uint64_t cr3;
    uint8_t* kstack;
    uint64_t wakeTick;
    uint64_t cpuTicks;
    Process* proc;        // null for kernel tasks
};

Task     g_tasks[MAX_TASKS]; // slot 0 is the boot context, which becomes the idle task
size_t   g_current = 0;
uint32_t g_nextPid = 1;
uint64_t g_switches = 0;
volatile uint64_t g_ticks = 0;
alignas(16) uint8_t g_cleanFpu[512];

Task& cur() { return g_tasks[g_current]; }

Task* find(uint32_t pid) {
    for (size_t i = 1; i < MAX_TASKS; ++i) {
        if (g_tasks[i].state != State::Free && g_tasks[i].pid == pid) return &g_tasks[i];
    }
    return nullptr;
}

void reap(Task& t) {
    kfree(t.kstack);
    t.kstack = nullptr;
    t.state = State::Free;
}

void reschedule() { asm volatile("int $48" : : : "memory"); }

Task* new_task(const char* name, uint64_t rip, uint64_t cs, uint64_t rsp, uint64_t ss) {
    Task* t = nullptr;
    for (size_t i = 1; i < MAX_TASKS && !t; ++i) {
        if (g_tasks[i].state == State::Free) t = &g_tasks[i];
    }
    if (!t) return nullptr;
    auto* stack = static_cast<uint8_t*>(kmalloc(KSTACK_SIZE));
    if (!stack) return nullptr;

    uint64_t top = reinterpret_cast<uint64_t>(stack + KSTACK_SIZE);
    auto* f = reinterpret_cast<InterruptFrame*>(top - sizeof(InterruptFrame) - 16);
    memset(f, 0, sizeof(*f));
    f->rip = rip;
    f->cs = cs;
    f->rflags = 0x202;
    f->rsp = rsp ? rsp : top - 8;
    f->ss = ss;

    memset(t, 0, sizeof(*t));
    memcpy(t->fpu, g_cleanFpu, sizeof(t->fpu));
    str_copy(t->name, name, sizeof(t->name));
    t->pid = g_nextPid++;
    t->rsp = reinterpret_cast<uint64_t>(f);
    t->cr3 = vmm_get_kernel_cr3();
    t->kstack = stack;
    return t;
}

} // namespace

namespace BriansKernel {

void scheduler_init() {
    asm volatile("fninit; fxsave %0" : "=m"(g_cleanFpu));
    // All SSE exceptions masked, the state Windows starts programs with.
    *reinterpret_cast<uint32_t*>(g_cleanFpu + 24) = 0x1F80;
    str_copy(g_tasks[0].name, "idle", sizeof(g_tasks[0].name));
    g_tasks[0].cr3 = vmm_get_kernel_cr3();
    g_tasks[0].state = State::Ready;
}

uint32_t scheduler_spawn_kernel(const char* name, void (*entry)()) {
    Task* t = new_task(name, reinterpret_cast<uint64_t>(entry), KERNEL_CS, 0, KERNEL_DS);
    if (!t) return 0;
    t->state = State::Ready;
    return t->pid;
}

uint32_t scheduler_spawn_ring3(const char* name, Process* proc, uint64_t rip, uint64_t rsp, bool detached) {
    Task* t = new_task(name, rip, USER_CS, rsp, USER_DS);
    if (!t) return 0;
    t->proc = proc;
    t->cr3 = proc->space->pml4Phys;
    t->detached = detached;
    proc->info->pid = t->pid;
    // Client IDs in the TEB: UniqueProcess and UniqueThread.
    auto* teb = reinterpret_cast<uint64_t*>(vmm_user_pte(proc->space, BriansAbi::TEB_VA) & PAGE_ADDR);
    teb[0x40 / 8] = t->pid;
    teb[0x48 / 8] = t->pid;
    t->state = State::Ready;
    return t->pid;
}

void scheduler_tick() {
    g_ticks = g_ticks + 1;
    ++cur().cpuTicks;
}

uint64_t scheduler_switch(uint64_t currentRsp) {
    Task& prev = cur();
    prev.rsp = currentRsp;
    if (prev.proc) asm volatile("fxsave %0" : "=m"(prev.fpu));

    for (size_t i = 1; i < MAX_TASKS; ++i) {
        Task& t = g_tasks[i];
        if (t.state == State::Sleeping && (t.wakeTick <= g_ticks || t.killPending)) t.state = State::Ready;
    }

    // Kernel tasks (desktop, shell) go first so the UI stays responsive under
    // load, then Ring-3 programs take turns. Idle runs only when nothing else can.
    size_t next = 0;
    for (int wantKernel = 1; wantKernel >= 0 && next == 0; --wantKernel) {
        for (size_t k = 1; k <= MAX_TASKS && next == 0; ++k) {
            size_t i = (g_current + k) % MAX_TASKS;
            if (i == 0 || g_tasks[i].state != State::Ready) continue;
            if ((g_tasks[i].proc == nullptr) == (wantKernel == 1)) next = i;
        }
    }

    if (next != g_current) {
        ++g_switches;
        g_current = next;
        Task& t = cur();
        if (t.kstack) usermode_set_kernel_stack(reinterpret_cast<uint64_t>(t.kstack + KSTACK_SIZE));
        if (t.cr3 != prev.cr3) vmm_switch_cr3(t.cr3);
        if (t.proc) wrmsr(0xC0000101, BriansAbi::TEB_VA); // GS base: Win64 finds the TEB here
    }
    if (cur().proc) asm volatile("fxrstor %0" : : "m"(cur().fpu));
    return cur().rsp;
}

bool scheduler_current_is_idle() { return g_current == 0; }

void task_sleep(uint64_t ticks) {
    if (g_current == 0) { asm volatile("sti; hlt"); return; }
    cur().wakeTick = g_ticks + ticks;
    cur().state = State::Sleeping;
    reschedule();
}

void task_sleep_ms(uint64_t ms) {
    uint64_t until = g_ticks + (ms * TIMER_HZ + 999) / 1000;
    do { task_sleep(until > g_ticks ? until - g_ticks : 1); } while (g_ticks < until && !task_abort_requested());
}

void task_exit(uint32_t code) {
    Task& t = cur();
    if (t.proc) {
        compositor_close_windows_of(t.pid);
        Process* p = t.proc;
        vmm_switch_cr3(vmm_get_kernel_cr3());
        t.cr3 = vmm_get_kernel_cr3();
        t.proc = nullptr;
        process_destroy(p);
    }
    t.exitCode = code;
    t.state = State::Zombie;
    for (;;) reschedule();
}

bool task_wait(uint32_t pid, uint64_t timeoutTicks, uint32_t* exitCode) {
    uint64_t start = g_ticks;
    for (;;) {
        Task* t = find(pid);
        if (!t) return false;
        if (t->state == State::Zombie) {
            if (exitCode) *exitCode = t->exitCode;
            reap(*t);
            return true;
        }
        if (g_ticks - start >= timeoutTicks || task_abort_requested()) return false;
        task_sleep(1);
    }
}

bool task_exists(uint32_t pid) { return find(pid) != nullptr; }

bool task_kill(uint32_t pid) {
    Task* t = find(pid);
    if (!t || !t->proc) return false; // kernel tasks and finished tasks cannot be killed
    t->killPending = true;
    return true;
}

bool task_abort_requested() { return cur().killPending; }

void task_check_abort() {
    if (cur().proc && cur().killPending) task_exit(0xC000013A); // STATUS_CONTROL_C_EXIT
}

uint32_t task_current_pid() { return cur().pid; }
Process* task_current_process() { return cur().proc; }

void scheduler_wake(uint32_t pid) {
    Task* t = find(pid);
    if (t && t->state == State::Sleeping) t->state = State::Ready;
}

void scheduler_reap_detached() {
    for (size_t i = 1; i < MAX_TASKS; ++i) {
        if (g_tasks[i].state == State::Zombie && g_tasks[i].detached) reap(g_tasks[i]);
    }
}

uint64_t scheduler_ticks() { return g_ticks; }
uint64_t scheduler_get_switch_count() { return g_switches; }

bool scheduler_task_info(size_t index, TaskInfo& out) {
    for (size_t i = 0; i < MAX_TASKS; ++i) {
        const Task& t = g_tasks[i];
        if (t.state == State::Free || index-- != 0) continue;
        out.pid = t.pid;
        out.name = t.name;
        out.user = t.proc != nullptr;
        out.state = i == g_current ? "running" : t.state == State::Ready ? "ready"
                  : t.state == State::Zombie ? "exited" : "waiting";
        out.cpuTicks = t.cpuTicks;
        out.memoryKiB = t.proc ? t.proc->space->mappedPages * 4 : 0;
        return true;
    }
    return false;
}

} // namespace BriansKernel
