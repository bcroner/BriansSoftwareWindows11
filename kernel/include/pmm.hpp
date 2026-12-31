// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stddef.h>
#include <stdint.h>

namespace BriansKernel {

struct MemoryStats {
    uint64_t totalBytes;
    uint64_t freeBytes;
    uint64_t usedBytes;
    size_t   heapAllocatedBytes;
    size_t   heapReservedBytes;
};

void  pmm_init(uint64_t mb2_addr);
void* pmm_alloc_page();
void* pmm_alloc_pages(size_t count); // physically contiguous
void  pmm_free_page(void* physAddr);
void  pmm_free_pages(void* physAddr, size_t count);
MemoryStats pmm_get_stats();

// Kernel heap. Grows on demand; adjacent free blocks are merged.
// The kernel is not preemptible, so no lock is needed. Never call from an IRQ.
void* kmalloc(size_t size);
void  kfree(void* ptr);

} // namespace BriansKernel
