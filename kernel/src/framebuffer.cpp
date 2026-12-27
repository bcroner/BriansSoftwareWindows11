// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "framebuffer.hpp"
#include "font8x16.hpp"

namespace {

struct [[gnu::packed]] MB2TagHeader {
    uint32_t type;
    uint32_t size;
};

struct [[gnu::packed]] MB2TagFramebuffer {
    uint32_t type;
    uint32_t size;
    uint64_t addr;
    uint32_t pitch;
    uint32_t width;
    uint32_t height;
    uint8_t  bpp;
    uint8_t  fb_type;
    uint16_t reserved;
};

inline void put_pixel(const BriansKernel::FramebufferInfo& fb, uint32_t x, uint32_t y, uint32_t argb) {
    if (x >= fb.width || y >= fb.height) return;
    volatile uint32_t* row = reinterpret_cast<volatile uint32_t*>(fb.addr + static_cast<uint64_t>(y) * fb.pitch);
    row[x] = argb;
}

} // namespace

namespace BriansKernel {

void fb_fill_rect(const FramebufferInfo& fb, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t argb) {
    for (uint32_t dy = 0; dy < h; ++dy) {
        for (uint32_t dx = 0; dx < w; ++dx) {
            put_pixel(fb, x + dx, y + dy, argb);
        }
    }
}

void fb_draw_char(const FramebufferInfo& fb, uint32_t x, uint32_t y, char c, uint32_t fg, uint32_t bg) {
    if (!fb.available) return;
    const uint8_t* glyph = get_glyph_8x16(c);
    for (uint32_t row = 0; row < 16; ++row) {
        uint8_t bits = glyph[row];
        for (uint32_t col = 0; col < 8; ++col) {
            uint32_t color = (bits & (0x80 >> col)) ? fg : bg;
            put_pixel(fb, x + col, y + row, color);
        }
    }
}

void fb_draw_string(const FramebufferInfo& fb, uint32_t x, uint32_t y, const char* str, uint32_t fg, uint32_t bg) {
    if (!fb.available || !str) return;
    uint32_t cx = x;
    for (uint32_t i = 0; str[i] != '\0'; ++i) {
        fb_draw_char(fb, cx, y, str[i], fg, bg);
        cx += 8;
    }
}

FramebufferInfo fb_init_from_multiboot2(uint64_t mb2_addr) {
    FramebufferInfo info{};
    if (mb2_addr == 0) return info;

    uint32_t totalSize = *reinterpret_cast<const uint32_t*>(mb2_addr);
    uint64_t ptr = mb2_addr + 8;
    uint64_t end = mb2_addr + totalSize;

    while (ptr < end) {
        const auto* tag = reinterpret_cast<const MB2TagHeader*>(ptr);
        if (tag->type == 0) break;

        if (tag->type == 8 && tag->size >= sizeof(MB2TagFramebuffer)) {
            const auto* fbTag = reinterpret_cast<const MB2TagFramebuffer*>(ptr);
            if (fbTag->fb_type == 1 && fbTag->bpp == 32) {
                info.addr = fbTag->addr;
                info.pitch = fbTag->pitch;
                info.width = fbTag->width;
                info.height = fbTag->height;
                info.bpp = fbTag->bpp;
                info.available = true;
                return info;
            }
        }

        uint32_t alignedSize = (tag->size + 7) & ~7U;
        ptr += alignedSize;
    }

    return info;
}

void fb_draw_desktop_scene(const FramebufferInfo& fb) {
    if (!fb.available) return;

    // 1. Windows 11-inspired vertical blue gradient wallpaper
    for (uint32_t y = 0; y < fb.height; ++y) {
        uint8_t r = static_cast<uint8_t>(10 + (y * 18) / fb.height);
        uint8_t g = static_cast<uint8_t>(36 + (y * 54) / fb.height);
        uint8_t b = static_cast<uint8_t>(84 + (y * 96) / fb.height);
        uint32_t color = (0xFFU << 24) | (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) | b;
        for (uint32_t x = 0; x < fb.width; ++x) {
            put_pixel(fb, x, y, color);
        }
    }

    // 2. Centered Terminal Window (760x460)
    uint32_t winW = 760;
    uint32_t winH = 460;
    uint32_t winX = (fb.width - winW) / 2;
    uint32_t winY = (fb.height - winH) / 2 - 20;

    fb_fill_rect(fb, winX - 2, winY - 2, winW + 4, winH + 4, 0xFF3A7BD5);
    fb_fill_rect(fb, winX, winY, winW, 36, 0xFF141E30);
    fb_fill_rect(fb, winX, winY + 36, winW, winH - 36, 0xFF0F172A);
    fb_fill_rect(fb, winX + winW - 32, winY + 8, 20, 20, 0xFFE63946);

    fb_draw_string(fb, winX + 14, winY + 10, "BriansSoftwareWindows11 Pro - Kernel Terminal (AGPLv3)", 0xFFF8FAFC, 0xFF141E30);
    fb_draw_char(fb, winX + winW - 26, winY + 10, 'X', 0xFFFFFFFF, 0xFFE63946);

    // 3. Bottom Centered Taskbar
    uint32_t tbH = 48;
    uint32_t tbY = fb.height - tbH;
    fb_fill_rect(fb, 0, tbY, fb.width, tbH, 0xFF0D1321);

    uint32_t startX = (fb.width / 2) - 80;
    uint32_t startY = tbY + 12;
    fb_fill_rect(fb, startX,      startY,      10, 10, 0xFF38B6FF);
    fb_fill_rect(fb, startX + 12, startY,      10, 10, 0xFF38B6FF);
    fb_fill_rect(fb, startX,      startY + 12, 10, 10, 0xFF38B6FF);
    fb_fill_rect(fb, startX + 12, startY + 12, 10, 10, 0xFF38B6FF);

    fb_fill_rect(fb, startX + 38, startY, 22, 22, 0xFFFFB703);
    fb_fill_rect(fb, startX + 72, startY, 22, 22, 0xFF2EC4B6);
    fb_fill_rect(fb, startX + 106, startY, 22, 22, 0xFF8338EC);

    fb_draw_string(fb, fb.width - 140, tbY + 16, "AGPLv3 | x86_64", 0xFF94A3B8, 0xFF0D1321);
}

} // namespace BriansKernel
