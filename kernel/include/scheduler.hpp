// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stddef.h>
#include <stdint.h>

namespace BriansKernel {

struct Process;

// Scheduling model: Ring-3 code is preempted by the 100 Hz timer. Kernel code is
// never preempted, only by its own sleeps, so kernel data needs no locks unless
// an operation sleeps half way through (see KMutex).
constexpr uint32_t TIMER_HZ = 100;

void     scheduler_init();
uint32_t scheduler_spawn_kernel(const char* name, void (*entry)());
uint32_t scheduler_spawn_ring3(const char* name, Process* proc, uint64_t rip, uint64_t rsp, bool detached);

void     task_sleep(uint64_t ticks);
void     task_sleep_ms(uint64_t ms);
[[noreturn]] void task_exit(uint32_t code);
bool     task_wait(uint32_t pid, uint64_t timeoutTicks, uint32_t* exitCode); // reaps on success
bool     task_exists(uint32_t pid);
bool     task_kill(uint32_t pid);  // takes effect when the task next leaves the kernel
bool     task_abort_requested();   // blocking kernel loops must poll this
uint32_t task_current_pid();
Process* task_current_process();
void     task_check_abort();       // exits the current Ring-3 task if it was killed
void     scheduler_wake(uint32_t pid);
void     scheduler_reap_detached();

uint64_t scheduler_ticks();
uint64_t scheduler_get_switch_count();

struct TaskInfo { uint32_t pid; const char* name; bool user; const char* state; uint64_t cpuTicks; size_t memoryKiB; };
bool     scheduler_task_info(size_t index, TaskInfo& out);

// Called from interrupt_dispatch; both return the stack pointer to resume.
void     scheduler_tick();
uint64_t scheduler_switch(uint64_t currentRsp);
bool     scheduler_current_is_idle();

// Only for operations that sleep while holding shared state.
class KMutex {
public:
    void lock() { while (m_held) task_sleep(1); m_held = true; }
    void unlock() { m_held = false; }
private:
    bool m_held = false;
};
struct KMutexGuard {
    explicit KMutexGuard(KMutex& m) : mutex(m) { mutex.lock(); }
    ~KMutexGuard() { mutex.unlock(); }
    KMutex& mutex;
};

} // namespace BriansKernel
