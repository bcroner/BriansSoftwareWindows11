// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "pmm.hpp"

namespace {

constexpr size_t PAGE_SIZE = 4096;
constexpr size_t MAX_PAGES = 131072; // Covers up to 512 MiB (131072 * 4 KiB)
uint8_t g_pageBitmap[MAX_PAGES / 8];

uint64_t g_totalBytes = 0;
uint64_t g_freeBytes = 0;

struct [[gnu::packed]] MB2TagHeader {
    uint32_t type;
    uint32_t size;
};

struct [[gnu::packed]] MB2MmapTag {
    uint32_t type;
    uint32_t size;
    uint32_t entry_size;
    uint32_t entry_version;
};

struct [[gnu::packed]] MB2MmapEntry {
    uint64_t base_addr;
    uint64_t length;
    uint32_t type; // 1 = Available RAM
    uint32_t reserved;
};

inline void bitmap_set(size_t pageIdx) {
    if (pageIdx < MAX_PAGES) g_pageBitmap[pageIdx / 8] |= (1U << (pageIdx % 8));
}

inline void bitmap_clear(size_t pageIdx) {
    if (pageIdx < MAX_PAGES) g_pageBitmap[pageIdx / 8] &= ~(1U << (pageIdx % 8));
}

inline bool bitmap_test(size_t pageIdx) {
    if (pageIdx >= MAX_PAGES) return true;
    return (g_pageBitmap[pageIdx / 8] & (1U << (pageIdx % 8))) != 0;
}

// Bump + Block-Header Kernel Heap backed by PMM pages
struct HeapBlock {
    size_t size;
    bool free;
    HeapBlock* next;
};

HeapBlock* g_heapHead = nullptr;
size_t g_heapAllocatedBytes = 0;

} // namespace

namespace BriansKernel {

void pmm_init(uint64_t mb2_addr) {
    // Mark all pages reserved by default
    for (size_t i = 0; i < sizeof(g_pageBitmap); ++i) {
        g_pageBitmap[i] = 0xFF;
    }
    g_totalBytes = 0;
    g_freeBytes = 0;

    if (mb2_addr == 0) return;

    uint32_t totalSize = *reinterpret_cast<const uint32_t*>(mb2_addr);
    uint64_t ptr = mb2_addr + 8;
    uint64_t end = mb2_addr + totalSize;

    while (ptr < end) {
        const auto* tag = reinterpret_cast<const MB2TagHeader*>(ptr);
        if (tag->type == 0) break;

        if (tag->type == 6 && tag->size >= sizeof(MB2MmapTag)) { // Memory map tag
            const auto* mmapTag = reinterpret_cast<const MB2MmapTag*>(ptr);
            uint64_t entryPtr = ptr + sizeof(MB2MmapTag);
            uint64_t tagEnd = ptr + mmapTag->size;

            while (entryPtr + mmapTag->entry_size <= tagEnd) {
                const auto* entry = reinterpret_cast<const MB2MmapEntry*>(entryPtr);
                if (entry->type == 1) {
                    g_totalBytes += entry->length;
                    uint64_t startPage = (entry->base_addr + PAGE_SIZE - 1) / PAGE_SIZE;
                    uint64_t endPage = (entry->base_addr + entry->length) / PAGE_SIZE;
                    for (uint64_t p = startPage; p < endPage && p < MAX_PAGES; ++p) {
                        bitmap_clear(static_cast<size_t>(p));
                        g_freeBytes += PAGE_SIZE;
                    }
                }
                entryPtr += mmapTag->entry_size;
            }
        }

        ptr += (tag->size + 7) & ~7U;
    }

    // Reserve first 16 MiB (0x00000000 - 0x01000000) for BIOS, VGA, Kernel ELF & Multiboot2 structures
    for (size_t p = 0; p < 4096 && p < MAX_PAGES; ++p) {
        if (!bitmap_test(p)) {
            bitmap_set(p);
            if (g_freeBytes >= PAGE_SIZE) g_freeBytes -= PAGE_SIZE;
        }
    }

    // Seed initial 64 KiB (16 pages) contiguous kernel heap
    void* heapBase = pmm_alloc_page();
    for (int i = 1; i < 16; ++i) {
        (void)pmm_alloc_page();
    }
    if (heapBase) {
        g_heapHead = reinterpret_cast<HeapBlock*>(heapBase);
        g_heapHead->size = (16 * PAGE_SIZE) - sizeof(HeapBlock);
        g_heapHead->free = true;
        g_heapHead->next = nullptr;
    }
}

void* pmm_alloc_page() {
    for (size_t p = 4096; p < MAX_PAGES; ++p) {
        if (!bitmap_test(p)) {
            bitmap_set(p);
            if (g_freeBytes >= PAGE_SIZE) g_freeBytes -= PAGE_SIZE;
            return reinterpret_cast<void*>(p * PAGE_SIZE);
        }
    }
    return nullptr;
}

void pmm_free_page(void* physAddr) {
    uint64_t addr = reinterpret_cast<uint64_t>(physAddr);
    size_t p = static_cast<size_t>(addr / PAGE_SIZE);
    if (p >= 4096 && p < MAX_PAGES && bitmap_test(p)) {
        bitmap_clear(p);
        g_freeBytes += PAGE_SIZE;
    }
}

MemoryStats pmm_get_stats() {
    MemoryStats st{};
    st.totalBytes = g_totalBytes;
    st.freeBytes = g_freeBytes;
    st.usedBytes = (g_totalBytes >= g_freeBytes) ? (g_totalBytes - g_freeBytes) : 0;
    st.heapAllocatedBytes = g_heapAllocatedBytes;
    return st;
}

void* kmalloc(size_t size) {
    if (size == 0 || !g_heapHead) return nullptr;
    size = (size + 15) & ~static_cast<size_t>(15); // 16-byte align

    HeapBlock* curr = g_heapHead;
    while (curr) {
        if (curr->free && curr->size >= size) {
            if (curr->size > size + sizeof(HeapBlock) + 32) {
                auto* split = reinterpret_cast<HeapBlock*>(
                    reinterpret_cast<uint8_t*>(curr) + sizeof(HeapBlock) + size);
                split->size = curr->size - size - sizeof(HeapBlock);
                split->free = true;
                split->next = curr->next;
                curr->size = size;
                curr->next = split;
            }
            curr->free = false;
            g_heapAllocatedBytes += curr->size;
            return reinterpret_cast<uint8_t*>(curr) + sizeof(HeapBlock);
        }
        curr = curr->next;
    }
    return nullptr;
}

void kfree(void* ptr) {
    if (!ptr) return;
    auto* block = reinterpret_cast<HeapBlock*>(
        reinterpret_cast<uint8_t*>(ptr) - sizeof(HeapBlock));
    if (!block->free) {
        block->free = true;
        if (g_heapAllocatedBytes >= block->size) {
            g_heapAllocatedBytes -= block->size;
        }
    }
}

} // namespace BriansKernel
