// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "framebuffer.hpp"
#include "font8x16.hpp"
#include "kutil.hpp"
#include "multiboot2.hpp"
#include "vmm.hpp"

namespace BriansKernel {

void Canvas::fill(Rect r, uint32_t color) {
    r = r.intersect(clip);
    if (r.empty()) return;
    for (int y = r.y; y < r.y + r.h; ++y) {
        void* d = pix + static_cast<size_t>(y) * static_cast<size_t>(w) + r.x;
        size_t n = static_cast<size_t>(r.w);
        asm volatile("rep stosl" : "+D"(d), "+c"(n) : "a"(color) : "memory");
    }
}

void Canvas::frame(Rect r, uint32_t color) {
    fill({ r.x, r.y, r.w, 1 }, color);
    fill({ r.x, r.y + r.h - 1, r.w, 1 }, color);
    fill({ r.x, r.y, 1, r.h }, color);
    fill({ r.x + r.w - 1, r.y, 1, r.h }, color);
}

void Canvas::line(int x0, int y0, int x1, int y1, uint32_t color) {
    // Coordinates may come from a program, so keep the walk bounded.
    auto far = [](int v) { return v < -16384 || v > 16384; };
    if (far(x0) || far(y0) || far(x1) || far(y1)) return;
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        if (clip.contains(x0, y0)) pix[static_cast<size_t>(y0) * static_cast<size_t>(w) + x0] = color;
        if (x0 == x1 && y0 == y1) return;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void Canvas::glyph(int x, int y, char c, uint32_t fg) {
    Rect r = Rect{ x, y, 8, 16 }.intersect(clip);
    if (r.empty()) return;
    const uint8_t* g = get_glyph_8x16(c);
    for (int py = r.y; py < r.y + r.h; ++py) {
        uint32_t* row = pix + static_cast<size_t>(py) * static_cast<size_t>(w);
        uint8_t bits = g[py - y];
        for (int px = r.x; px < r.x + r.w; ++px) {
            if (bits & (0x80 >> (px - x))) row[px] = fg;
        }
    }
}

void Canvas::text(int x, int y, const char* s, size_t len, uint32_t fg) {
    if (y >= clip.y + clip.h || y + 16 <= clip.y) return;
    for (size_t i = 0; i < len && x < clip.x + clip.w; ++i, x += 8) glyph(x, y, s[i], fg);
}

void Canvas::text(int x, int y, const char* s, uint32_t fg) { text(x, y, s, str_len(s), fg); }

void Canvas::blit(int x, int y, const uint32_t* src, int srcW, int srcH) {
    Rect r = Rect{ x, y, srcW, srcH }.intersect(clip);
    if (r.empty()) return;
    for (int py = r.y; py < r.y + r.h; ++py) {
        memcpy(pix + static_cast<size_t>(py) * static_cast<size_t>(w) + r.x,
               src + static_cast<size_t>(py - y) * static_cast<size_t>(srcW) + (r.x - x),
               static_cast<size_t>(r.w) * 4);
    }
}

FramebufferInfo fb_init_from_multiboot2(uint64_t mb2_addr) {
    FramebufferInfo info{};
    if (mb2_addr == 0) return info;
    const auto* tag = reinterpret_cast<const MB2FramebufferTag*>(mb2_find_tag(mb2_addr, MB2_TAG_FRAMEBUFFER));
    if (!tag || tag->fbType != 1 || (tag->bpp != 32 && tag->bpp != 24)) return info;
    if (tag->width < 800 || tag->height < 600 || tag->width > 7680 || tag->height > 4320) return info;
    info.base = static_cast<volatile uint8_t*>(vmm_map_mmio(tag->addr, static_cast<uint64_t>(tag->pitch) * tag->height));
    info.pitch = tag->pitch;
    info.width = tag->width;
    info.height = tag->height;
    info.bytesPerPixel = tag->bpp / 8;
    info.redPos = tag->redPos;
    info.greenPos = tag->greenPos;
    info.bluePos = tag->bluePos;
    info.available = info.base != nullptr;
    return info;
}

void fb_present(const FramebufferInfo& fb, const Canvas& back, Rect r) {
    r = r.intersect({ 0, 0, back.w, back.h });
    if (r.empty()) return;
    bool native = fb.bytesPerPixel == 4 && fb.redPos == 16 && fb.greenPos == 8 && fb.bluePos == 0;
    for (int y = r.y; y < r.y + r.h; ++y) {
        const uint32_t* src = back.pix + static_cast<size_t>(y) * static_cast<size_t>(back.w) + r.x;
        volatile uint8_t* dst = fb.base + static_cast<size_t>(y) * fb.pitch + static_cast<size_t>(r.x) * fb.bytesPerPixel;
        if (native) {
            memcpy(const_cast<uint8_t*>(dst), src, static_cast<size_t>(r.w) * 4);
            continue;
        }
        for (int x = 0; x < r.w; ++x, dst += fb.bytesPerPixel) {
            uint32_t c = src[x];
            uint32_t v = (((c >> 16) & 0xFF) << fb.redPos) | (((c >> 8) & 0xFF) << fb.greenPos) | ((c & 0xFF) << fb.bluePos);
            for (int b = 0; b < fb.bytesPerPixel; ++b) dst[b] = static_cast<uint8_t>(v >> (b * 8));
        }
    }
}

} // namespace BriansKernel
