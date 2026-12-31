// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stddef.h>
#include <stdint.h>

namespace BriansKernel {

constexpr uint64_t PAGE_PRESENT = 1ULL << 0;
constexpr uint64_t PAGE_WRITE   = 1ULL << 1;
constexpr uint64_t PAGE_USER    = 1ULL << 2;
constexpr uint64_t PAGE_HUGE    = 1ULL << 7;
constexpr uint64_t PAGE_NX      = 1ULL << 63;
constexpr uint64_t PAGE_ADDR    = 0x000FFFFFFFFFF000ULL;

// 0 .. 4 GiB is the supervisor-only identity map, shared by every process.
// Everything a process owns lives above it, inside PML4 slot 0.
constexpr uint64_t USER_SPACE_START = 0x0000000100000000ULL;
constexpr uint64_t USER_SPACE_END   = 0x0000008000000000ULL;

struct AddressSpace {
    uint64_t pml4Phys;
    size_t   mappedPages;
};

void     vmm_init();
uint64_t vmm_get_kernel_cr3();
void     vmm_switch_cr3(uint64_t pml4Phys);
// Returns a kernel pointer for a device range, mapping it if it sits above 4 GiB.
void*    vmm_map_mmio(uint64_t phys, uint64_t size);

AddressSpace* vmm_create_process_space();
void vmm_destroy_process_space(AddressSpace* space); // frees every user page too
bool vmm_map_user_page(AddressSpace* space, uint64_t virt, uint64_t phys, bool writable, bool executable);
bool vmm_unmap_user_page(AddressSpace* space, uint64_t virt); // frees the frame
bool vmm_protect_user_page(AddressSpace* space, uint64_t virt, bool writable, bool executable);
uint64_t vmm_user_pte(AddressSpace* space, uint64_t virt); // 0 when unmapped

} // namespace BriansKernel
