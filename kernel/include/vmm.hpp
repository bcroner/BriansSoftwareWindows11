// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stdint.h>
#include <stddef.h>

namespace BriansKernel {

constexpr uint64_t PAGE_PRESENT = (1ULL << 0);
constexpr uint64_t PAGE_WRITE   = (1ULL << 1);
constexpr uint64_t PAGE_USER    = (1ULL << 2);
constexpr uint64_t PAGE_HUGE    = (1ULL << 7);

struct AddressSpace {
    uint64_t pml4Phys;
    uint64_t* allocatedTables[64];
    size_t tableCount;
};

void vmm_init();
uint64_t vmm_get_kernel_cr3();
void vmm_switch_cr3(uint64_t pml4Phys);

// Creates an isolated per-process PML4 (clones kernel high/low tables with U/S=0, maps Ring-3 pages with U/S=1)
AddressSpace* vmm_create_process_space();
bool vmm_map_user_page(AddressSpace* space, uint64_t virtAddr, uint64_t physAddr, bool writable);
void vmm_destroy_process_space(AddressSpace* space);

} // namespace BriansKernel
