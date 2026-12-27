// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stdint.h>

namespace BriansKernel {

struct FramebufferInfo {
    uint64_t addr;
    uint32_t pitch;
    uint32_t width;
    uint32_t height;
    uint8_t  bpp;
    bool     available;
};

FramebufferInfo fb_init_from_multiboot2(uint64_t mb2_addr);
void fb_draw_desktop_scene(const FramebufferInfo& fb);

} // namespace BriansKernel
