// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "vmm.hpp"
#include "pmm.hpp"
#include "kutil.hpp"

namespace {

using namespace BriansKernel;

uint64_t g_kernelCr3 = 0;
uint64_t g_nxMask = 0;

uint64_t* table_of(uint64_t entry) { return reinterpret_cast<uint64_t*>(entry & PAGE_ADDR); }

uint64_t* alloc_table() {
    auto* t = static_cast<uint64_t*>(pmm_alloc_page());
    if (t) memset(t, 0, 4096);
    return t;
}

uint64_t* descend(uint64_t* table, size_t idx, bool create, uint64_t flags) {
    if (table[idx] & PAGE_PRESENT) return (table[idx] & PAGE_HUGE) ? nullptr : table_of(table[idx]);
    if (!create) return nullptr;
    uint64_t* next = alloc_table();
    if (next) table[idx] = reinterpret_cast<uint64_t>(next) | flags;
    return next;
}

uint64_t* user_leaf(AddressSpace* s, uint64_t virt, bool create) {
    if (!s || virt < USER_SPACE_START || virt >= USER_SPACE_END) return nullptr;
    constexpr uint64_t dir = PAGE_PRESENT | PAGE_WRITE | PAGE_USER;
    auto* pdpt = table_of(reinterpret_cast<uint64_t*>(s->pml4Phys)[0]);
    uint64_t* pd = descend(pdpt, (virt >> 30) & 0x1FF, create, dir);
    uint64_t* pt = pd ? descend(pd, (virt >> 21) & 0x1FF, create, dir) : nullptr;
    return pt ? &pt[(virt >> 12) & 0x1FF] : nullptr;
}

uint64_t leaf_flags(bool writable, bool executable) {
    return PAGE_PRESENT | PAGE_USER | (writable ? PAGE_WRITE : 0) | (executable ? 0 : g_nxMask);
}

void invlpg(uint64_t virt) { asm volatile("invlpg (%0)" : : "r"(virt) : "memory"); }

} // namespace

namespace BriansKernel {

void vmm_init() {
    asm volatile("mov %%cr3, %0" : "=r"(g_kernelCr3));
    uint32_t a = 0x80000001, b, c, d;
    asm volatile("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    if (d & (1U << 20)) { // CPU supports no-execute pages
        wrmsr(0xC0000080, rdmsr(0xC0000080) | (1ULL << 11));
        g_nxMask = PAGE_NX;
    }
}

uint64_t vmm_get_kernel_cr3() { return g_kernelCr3; }

void vmm_switch_cr3(uint64_t pml4Phys) { asm volatile("mov %0, %%cr3" : : "r"(pml4Phys) : "memory"); }

void* vmm_map_mmio(uint64_t phys, uint64_t size) {
    if (phys + size <= USER_SPACE_START) return reinterpret_cast<void*>(phys);
    // Mirror it into PML4 slot 1. Call this before any process exists: new
    // address spaces copy the kernel's upper PML4 slots when they are created.
    if (phys + size > (1ULL << 39)) return nullptr;
    constexpr uint64_t BASE = 1ULL << 39;
    auto* pml4 = reinterpret_cast<uint64_t*>(g_kernelCr3 & PAGE_ADDR);
    for (uint64_t p = phys & ~0x1FFFFFULL; p < phys + size; p += 0x200000) {
        uint64_t* pdpt = descend(pml4, 1, true, PAGE_PRESENT | PAGE_WRITE);
        uint64_t* pd = pdpt ? descend(pdpt, (p >> 30) & 0x1FF, true, PAGE_PRESENT | PAGE_WRITE) : nullptr;
        if (!pd) return nullptr;
        pd[(p >> 21) & 0x1FF] = p | PAGE_PRESENT | PAGE_WRITE | PAGE_HUGE;
    }
    vmm_switch_cr3(g_kernelCr3);
    return reinterpret_cast<void*>(BASE + phys);
}

AddressSpace* vmm_create_process_space() {
    auto* space = static_cast<AddressSpace*>(kmalloc(sizeof(AddressSpace)));
    uint64_t* pml4 = alloc_table();
    uint64_t* pdpt = alloc_table();
    if (!space || !pml4 || !pdpt) {
        kfree(space);
        if (pml4) pmm_free_page(pml4);
        if (pdpt) pmm_free_page(pdpt);
        return nullptr;
    }
    const auto* kernPml4 = reinterpret_cast<const uint64_t*>(g_kernelCr3 & PAGE_ADDR);
    memcpy(pml4, kernPml4, 4096);
    // Private PDPT: slots 0-3 point at the shared supervisor-only identity map.
    memcpy(pdpt, table_of(kernPml4[0]), 4 * sizeof(uint64_t));
    pml4[0] = reinterpret_cast<uint64_t>(pdpt) | PAGE_PRESENT | PAGE_WRITE | PAGE_USER;
    space->pml4Phys = reinterpret_cast<uint64_t>(pml4);
    space->mappedPages = 0;
    return space;
}

bool vmm_map_user_page(AddressSpace* s, uint64_t virt, uint64_t phys, bool writable, bool executable) {
    uint64_t* pte = user_leaf(s, virt, true);
    if (!pte || (*pte & PAGE_PRESENT)) return false;
    *pte = (phys & PAGE_ADDR) | leaf_flags(writable, executable);
    ++s->mappedPages;
    return true;
}

bool vmm_unmap_user_page(AddressSpace* s, uint64_t virt) {
    uint64_t* pte = user_leaf(s, virt, false);
    if (!pte || !(*pte & PAGE_PRESENT)) return false;
    pmm_free_page(table_of(*pte));
    *pte = 0;
    --s->mappedPages;
    invlpg(virt);
    return true;
}

bool vmm_protect_user_page(AddressSpace* s, uint64_t virt, bool writable, bool executable) {
    uint64_t* pte = user_leaf(s, virt, false);
    if (!pte || !(*pte & PAGE_PRESENT)) return false;
    *pte = (*pte & PAGE_ADDR) | leaf_flags(writable, executable);
    invlpg(virt);
    return true;
}

uint64_t vmm_user_pte(AddressSpace* s, uint64_t virt) {
    uint64_t* pte = user_leaf(s, virt, false);
    return (pte && (*pte & PAGE_PRESENT)) ? *pte : 0;
}

void vmm_destroy_process_space(AddressSpace* s) {
    if (!s) return;
    auto* pml4 = reinterpret_cast<uint64_t*>(s->pml4Phys);
    uint64_t* pdpt = table_of(pml4[0]);
    for (size_t i = USER_SPACE_START >> 30; i < 512; ++i) {
        if (!(pdpt[i] & PAGE_PRESENT)) continue;
        uint64_t* pd = table_of(pdpt[i]);
        for (size_t j = 0; j < 512; ++j) {
            if (!(pd[j] & PAGE_PRESENT)) continue;
            uint64_t* pt = table_of(pd[j]);
            for (size_t k = 0; k < 512; ++k) {
                if (pt[k] & PAGE_PRESENT) pmm_free_page(table_of(pt[k]));
            }
            pmm_free_page(pt);
        }
        pmm_free_page(pd);
    }
    pmm_free_page(pdpt);
    pmm_free_page(pml4);
    kfree(s);
}

} // namespace BriansKernel
