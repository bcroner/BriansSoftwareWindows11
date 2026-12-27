// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stdint.h>
#include <stddef.h>

namespace BriansKernel {

struct MemoryStats {
    uint64_t totalBytes;
    uint64_t freeBytes;
    uint64_t usedBytes;
    size_t   heapAllocatedBytes;
};

void pmm_init(uint64_t mb2_addr);
void* pmm_alloc_page();
void pmm_free_page(void* physAddr);
MemoryStats pmm_get_stats();

void* kmalloc(size_t size);
void kfree(void* ptr);

} // namespace BriansKernel
