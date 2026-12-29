// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stdint.h>
#include <stddef.h>
#include "vmm.hpp"

namespace BriansKernel {

void scheduler_init();
void scheduler_spawn(const char* name, void (*entryPoint)());
uint32_t scheduler_spawn_ring3(const char* name, uint64_t entryRip, uint64_t userRsp,
                               AddressSpace* procSpace, void** ownedPages, size_t ownedPageCount);
void scheduler_exit_current_ring3();
void scheduler_yield();
void scheduler_on_timer_tick();
void scheduler_print_tasks();
uint64_t scheduler_get_preempt_count();
void scheduler_set_current_cr3(uint64_t cr3Phys);

} // namespace BriansKernel

extern "C" uint64_t scheduler_preempt_irq0(uint64_t currentRsp);
