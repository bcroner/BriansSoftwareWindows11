// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "pmm.hpp"
#include "multiboot2.hpp"
#include "kutil.hpp"

extern "C" uint8_t __kernel_end[];

namespace {

constexpr size_t PAGE_SIZE = 4096;
constexpr size_t MAX_PAGES = 1048576; // the 4 GiB covered by the identity map
constexpr size_t LOW_RESERVED_PAGES = 4096; // first 16 MiB: firmware, VGA, kernel image

uint8_t  g_pageBitmap[MAX_PAGES / 8]; // 1 = in use
uint64_t g_totalBytes = 0;
uint64_t g_freePages = 0;
size_t   g_topPage = 0;
size_t   g_searchHint = 0;

bool page_used(size_t p) { return (g_pageBitmap[p / 8] >> (p % 8)) & 1U; }

void page_reserve(size_t p) {
    if (p < MAX_PAGES && !page_used(p)) {
        g_pageBitmap[p / 8] = static_cast<uint8_t>(g_pageBitmap[p / 8] | (1U << (p % 8)));
        --g_freePages;
    }
}

void page_release(size_t p) {
    if (p < MAX_PAGES && page_used(p)) {
        g_pageBitmap[p / 8] = static_cast<uint8_t>(g_pageBitmap[p / 8] & ~(1U << (p % 8)));
        ++g_freePages;
    }
}

void reserve_range(uint64_t start, uint64_t end) {
    for (uint64_t p = start / PAGE_SIZE; p < (end + PAGE_SIZE - 1) / PAGE_SIZE && p < MAX_PAGES; ++p) {
        page_reserve(static_cast<size_t>(p));
    }
}

struct alignas(16) HeapBlock {
    size_t     size; // payload bytes
    HeapBlock* next;
    uint64_t   state; // HEAP_USED or HEAP_FREE; anything else is corruption
};

constexpr uint64_t HEAP_USED = 0x4252494E55534544ULL;
constexpr uint64_t HEAP_FREE = 0x4252494E46524545ULL;
constexpr size_t   HEAP_CHUNK_PAGES = 256; // grow by at least 1 MiB

HeapBlock* g_heapHead = nullptr;
size_t     g_heapAllocated = 0;
size_t     g_heapReserved = 0;

HeapBlock* block_end(HeapBlock* b) {
    return reinterpret_cast<HeapBlock*>(reinterpret_cast<uint8_t*>(b + 1) + b->size);
}

void merge_following(HeapBlock* b) {
    while (b->next && b->next->state == HEAP_FREE && block_end(b) == b->next) {
        b->size += sizeof(HeapBlock) + b->next->size;
        b->next = b->next->next;
    }
}

bool heap_grow(size_t need) {
    size_t pages = (need + sizeof(HeapBlock) + PAGE_SIZE - 1) / PAGE_SIZE;
    if (pages < HEAP_CHUNK_PAGES) pages = HEAP_CHUNK_PAGES;
    auto* b = static_cast<HeapBlock*>(BriansKernel::pmm_alloc_pages(pages));
    if (!b) return false;
    b->size = pages * PAGE_SIZE - sizeof(HeapBlock);
    b->state = HEAP_FREE;
    b->next = nullptr;
    g_heapReserved += pages * PAGE_SIZE;

    // Keep the list address-ordered so neighbours can merge.
    if (!g_heapHead || b < g_heapHead) {
        b->next = g_heapHead;
        g_heapHead = b;
        merge_following(b);
        return true;
    }
    HeapBlock* prev = g_heapHead;
    while (prev->next && prev->next < b) prev = prev->next;
    b->next = prev->next;
    prev->next = b;
    merge_following(b);
    if (prev->state == HEAP_FREE) merge_following(prev);
    return true;
}

} // namespace

namespace BriansKernel {

void pmm_init(uint64_t mb2_addr) {
    memset(g_pageBitmap, 0xFF, sizeof(g_pageBitmap));
    if (mb2_addr == 0) return;

    if (const MB2Tag* tag = mb2_find_tag(mb2_addr, MB2_TAG_MMAP)) {
        const auto* mmap = reinterpret_cast<const MB2MmapTag*>(tag);
        uint64_t entry = reinterpret_cast<uint64_t>(mmap + 1);
        uint64_t end = reinterpret_cast<uint64_t>(tag) + tag->size;
        for (; entry + sizeof(MB2MmapEntry) <= end; entry += mmap->entrySize) {
            const auto* e = reinterpret_cast<const MB2MmapEntry*>(entry);
            if (e->type != 1) continue;
            g_totalBytes += e->length;
            uint64_t first = (e->base + PAGE_SIZE - 1) / PAGE_SIZE;
            uint64_t last = (e->base + e->length) / PAGE_SIZE;
            for (uint64_t p = first; p < last && p < MAX_PAGES; ++p) {
                page_release(static_cast<size_t>(p));
                if (p >= g_topPage) g_topPage = static_cast<size_t>(p) + 1;
            }
        }
    }

    // Keep the kernel, the boot information and every GRUB module out of the pool.
    reserve_range(0, LOW_RESERVED_PAGES * PAGE_SIZE);
    reserve_range(0x100000, reinterpret_cast<uint64_t>(__kernel_end));
    reserve_range(mb2_addr, mb2_addr + mb2_total_size(mb2_addr));
    for (const MB2Tag* t = mb2_find_tag(mb2_addr, MB2_TAG_MODULE); t; t = mb2_next_tag(mb2_addr, t, MB2_TAG_MODULE)) {
        const auto* m = reinterpret_cast<const MB2ModuleTag*>(t);
        reserve_range(m->start, m->end);
    }
    g_searchHint = LOW_RESERVED_PAGES;
}

void* pmm_alloc_pages(size_t count) {
    if (count == 0 || count > g_freePages) return nullptr;
    for (int pass = 0; pass < 2; ++pass) {
        size_t run = 0;
        for (size_t p = pass == 0 ? g_searchHint : LOW_RESERVED_PAGES; p < g_topPage; ++p) {
            run = page_used(p) ? 0 : run + 1;
            if (run == count) {
                size_t first = p + 1 - count;
                for (size_t i = 0; i < count; ++i) page_reserve(first + i);
                g_searchHint = p + 1;
                return reinterpret_cast<void*>(first * PAGE_SIZE);
            }
        }
    }
    return nullptr;
}

void* pmm_alloc_page() { return pmm_alloc_pages(1); }

void pmm_free_page(void* physAddr) {
    size_t p = reinterpret_cast<uint64_t>(physAddr) / PAGE_SIZE;
    if (p < LOW_RESERVED_PAGES) return;
    page_release(p);
    if (p < g_searchHint) g_searchHint = p;
}

void pmm_free_pages(void* physAddr, size_t count) {
    for (size_t i = 0; i < count; ++i) pmm_free_page(static_cast<uint8_t*>(physAddr) + i * PAGE_SIZE);
}

MemoryStats pmm_get_stats() {
    MemoryStats st{};
    st.totalBytes = g_totalBytes;
    st.freeBytes = g_freePages * PAGE_SIZE;
    st.usedBytes = st.totalBytes > st.freeBytes ? st.totalBytes - st.freeBytes : 0;
    st.heapAllocatedBytes = g_heapAllocated;
    st.heapReservedBytes = g_heapReserved;
    return st;
}

void* kmalloc(size_t size) {
    if (size == 0 || size > (1ULL << 30)) return nullptr;
    size = (size + 15) & ~static_cast<size_t>(15);
    for (int attempt = 0; attempt < 2; ++attempt) {
        for (HeapBlock* b = g_heapHead; b; b = b->next) {
            if (b->state != HEAP_FREE || b->size < size) continue;
            if (b->size >= size + sizeof(HeapBlock) + 32) {
                auto* rest = reinterpret_cast<HeapBlock*>(reinterpret_cast<uint8_t*>(b + 1) + size);
                rest->size = b->size - size - sizeof(HeapBlock);
                rest->state = HEAP_FREE;
                rest->next = b->next;
                b->size = size;
                b->next = rest;
            }
            b->state = HEAP_USED;
            g_heapAllocated += b->size;
            return b + 1;
        }
        if (!heap_grow(size)) return nullptr;
    }
    return nullptr;
}

void kfree(void* ptr) {
    if (!ptr) return;
    HeapBlock* b = static_cast<HeapBlock*>(ptr) - 1;
    if (b->state != HEAP_USED) {
        serial_print("[HEAP] Ignored invalid or double free.\n");
        return;
    }
    b->state = HEAP_FREE;
    g_heapAllocated -= b->size;
    merge_following(b);
    HeapBlock* prev = nullptr;
    for (HeapBlock* p = g_heapHead; p && p < b; p = p->next) prev = p;
    if (prev && prev->state == HEAP_FREE && block_end(prev) == b) {
        merge_following(prev);
        b = prev;
        prev = nullptr;
        for (HeapBlock* p = g_heapHead; p && p < b; p = p->next) prev = p;
    }
    // Give large, page-aligned free runs back, so one big buffer does not stay reserved.
    size_t bytes = b->size + sizeof(HeapBlock);
    if (bytes > HEAP_CHUNK_PAGES * PAGE_SIZE && reinterpret_cast<uint64_t>(b) % PAGE_SIZE == 0 && bytes % PAGE_SIZE == 0) {
        (prev ? prev->next : g_heapHead) = b->next;
        g_heapReserved -= bytes;
        BriansKernel::pmm_free_pages(b, bytes / PAGE_SIZE);
    }
}

} // namespace BriansKernel
