// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stdint.h>

namespace BriansKernel {

constexpr uint32_t MB2_TAG_MODULE      = 3;
constexpr uint32_t MB2_TAG_MMAP        = 6;
constexpr uint32_t MB2_TAG_FRAMEBUFFER = 8;

struct [[gnu::packed]] MB2Tag { uint32_t type; uint32_t size; };
struct [[gnu::packed]] MB2ModuleTag { uint32_t type, size, start, end; char name[1]; };
struct [[gnu::packed]] MB2MmapTag { uint32_t type, size, entrySize, entryVersion; };
struct [[gnu::packed]] MB2MmapEntry { uint64_t base, length; uint32_t type, reserved; };
struct [[gnu::packed]] MB2FramebufferTag {
    uint32_t type, size;
    uint64_t addr;
    uint32_t pitch, width, height;
    uint8_t  bpp, fbType;
    uint16_t reserved;
    uint8_t  redPos, redSize, greenPos, greenSize, bluePos, blueSize;
};

inline uint32_t mb2_total_size(uint64_t info) { return *reinterpret_cast<const uint32_t*>(info); }

inline const MB2Tag* mb2_scan(uint64_t info, uint64_t from, uint32_t type) {
    uint64_t end = info + mb2_total_size(info);
    while (from + sizeof(MB2Tag) <= end) {
        const auto* t = reinterpret_cast<const MB2Tag*>(from);
        if (t->type == 0 || t->size < sizeof(MB2Tag)) return nullptr;
        if (t->type == type) return t;
        from += (t->size + 7ULL) & ~7ULL;
    }
    return nullptr;
}
inline const MB2Tag* mb2_find_tag(uint64_t info, uint32_t type) { return mb2_scan(info, info + 8, type); }
inline const MB2Tag* mb2_next_tag(uint64_t info, const MB2Tag* t, uint32_t type) {
    return mb2_scan(info, reinterpret_cast<uint64_t>(t) + ((t->size + 7ULL) & ~7ULL), type);
}

} // namespace BriansKernel
