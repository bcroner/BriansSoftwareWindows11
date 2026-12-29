// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "vmm.hpp"
#include "pmm.hpp"

namespace {

uint64_t g_kernelCr3 = 0;

void zero_page(void* page) {
    auto* p = static_cast<uint64_t*>(page);
    for (size_t i = 0; i < 512; ++i) p[i] = 0;
}

uint64_t* alloc_table(BriansKernel::AddressSpace* space) {
    void* phys = BriansKernel::pmm_alloc_page();
    if (!phys) return nullptr;
    zero_page(phys);
    if (space && space->tableCount < 64) {
        space->allocatedTables[space->tableCount++] = static_cast<uint64_t*>(phys);
    }
    return static_cast<uint64_t*>(phys);
}

} // namespace

namespace BriansKernel {

void vmm_init() {
    uint64_t cr3 = 0;
    asm volatile("mov %%cr3, %0" : "=r"(cr3));
    g_kernelCr3 = cr3;
}

uint64_t vmm_get_kernel_cr3() {
    return g_kernelCr3;
}

void vmm_switch_cr3(uint64_t pml4Phys) {
    asm volatile("mov %0, %%cr3" : : "r"(pml4Phys) : "memory");
}

AddressSpace* vmm_create_process_space() {
    auto* space = static_cast<AddressSpace*>(kmalloc(sizeof(AddressSpace)));
    if (!space) return nullptr;
    space->tableCount = 0;

    uint64_t* procPml4 = alloc_table(space);
    if (!procPml4) {
        kfree(space);
        return nullptr;
    }
    space->pml4Phys = reinterpret_cast<uint64_t>(procPml4);

    // Clone all active kernel/UEFI PML4 entries so high-memory UEFI GOP framebuffer & MMIO stay valid
    const auto* kernPml4 = reinterpret_cast<const uint64_t*>(g_kernelCr3 & ~0xFFFULL);
    for (size_t i = 0; i < 512; ++i) {
        procPml4[i] = kernPml4[i];
    }

    // Clone PML4[0] into private PDPT & PDs so user mappings at 0x0000000140000000 never leak into kernel CR3
    if (kernPml4[0] & PAGE_PRESENT) {
        const auto* kernPdpt = reinterpret_cast<const uint64_t*>(kernPml4[0] & ~0xFFFULL);
        uint64_t* procPdpt = alloc_table(space);
        if (!procPdpt) {
            vmm_destroy_process_space(space);
            return nullptr;
        }
        procPml4[0] = reinterpret_cast<uint64_t>(procPdpt) | PAGE_PRESENT | PAGE_WRITE | PAGE_USER;

        for (size_t i = 0; i < 512; ++i) {
            procPdpt[i] = kernPdpt[i];
        }

        // Give PDPT[5] (0x140000000 .. 0x17FFFFFFF) a clean private Page Directory
        uint64_t* userPd = alloc_table(space);
        if (!userPd) {
            vmm_destroy_process_space(space);
            return nullptr;
        }
        procPdpt[5] = reinterpret_cast<uint64_t>(userPd) | PAGE_PRESENT | PAGE_WRITE | PAGE_USER;
    }

    return space;
}

bool vmm_map_user_page(AddressSpace* space, uint64_t virtAddr, uint64_t physAddr, bool writable) {
    if (!space) return false;

    uint64_t pml4Idx = (virtAddr >> 39) & 0x1FF;
    uint64_t pdptIdx = (virtAddr >> 30) & 0x1FF;
    uint64_t pdIdx   = (virtAddr >> 21) & 0x1FF;
    uint64_t ptIdx   = (virtAddr >> 12) & 0x1FF;

    uint64_t dirFlags = PAGE_PRESENT | PAGE_WRITE | PAGE_USER;
    auto* pml4 = reinterpret_cast<uint64_t*>(space->pml4Phys);

    uint64_t* pdpt = nullptr;
    if (pml4[pml4Idx] & PAGE_PRESENT) {
        pml4[pml4Idx] |= PAGE_USER;
        pdpt = reinterpret_cast<uint64_t*>(pml4[pml4Idx] & ~0xFFFULL);
    } else {
        pdpt = alloc_table(space);
        if (!pdpt) return false;
        pml4[pml4Idx] = reinterpret_cast<uint64_t>(pdpt) | dirFlags;
    }

    uint64_t* pd = nullptr;
    if (pdpt[pdptIdx] & PAGE_PRESENT) {
        pdpt[pdptIdx] |= PAGE_USER;
        pd = reinterpret_cast<uint64_t*>(pdpt[pdptIdx] & ~0xFFFULL);
    } else {
        pd = alloc_table(space);
        if (!pd) return false;
        pdpt[pdptIdx] = reinterpret_cast<uint64_t>(pd) | dirFlags;
    }

    uint64_t* pt = nullptr;
    if ((pd[pdIdx] & PAGE_PRESENT) && !(pd[pdIdx] & PAGE_HUGE)) {
        pd[pdIdx] |= PAGE_USER;
        pt = reinterpret_cast<uint64_t*>(pd[pdIdx] & ~0xFFFULL);
    } else {
        pt = alloc_table(space);
        if (!pt) return false;
        pd[pdIdx] = reinterpret_cast<uint64_t>(pt) | dirFlags;
    }

    uint64_t leafFlags = PAGE_PRESENT | PAGE_USER | (writable ? PAGE_WRITE : 0);
    pt[ptIdx] = (physAddr & ~0xFFFULL) | leafFlags;
    return true;
}

void vmm_destroy_process_space(AddressSpace* space) {
    if (!space) return;
    for (size_t i = 0; i < space->tableCount; ++i) {
        if (space->allocatedTables[i]) {
            pmm_free_page(space->allocatedTables[i]);
        }
    }
    kfree(space);
}

} // namespace BriansKernel
