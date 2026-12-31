// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stddef.h>
#include <stdint.h>

namespace BriansKernel {

struct Rect {
    int x, y, w, h;
    bool empty() const { return w <= 0 || h <= 0; }
    bool contains(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    Rect intersect(const Rect& o) const {
        int l = x > o.x ? x : o.x, t = y > o.y ? y : o.y;
        int r = x + w < o.x + o.w ? x + w : o.x + o.w, b = y + h < o.y + o.h ? y + h : o.y + o.h;
        return { l, t, r - l, b - t };
    }
    Rect unite(const Rect& o) const {
        if (empty()) return o;
        if (o.empty()) return *this;
        int l = x < o.x ? x : o.x, t = y < o.y ? y : o.y;
        int r = x + w > o.x + o.w ? x + w : o.x + o.w, b = y + h > o.y + o.h ? y + h : o.y + o.h;
        return { l, t, r - l, b - t };
    }
};

// A 32-bit 0xAARRGGBB drawing surface. All drawing is clipped.
struct Canvas {
    uint32_t* pix;
    int  w, h;
    Rect clip;

    void fill(Rect r, uint32_t color);
    void frame(Rect r, uint32_t color); // one-pixel outline
    void line(int x0, int y0, int x1, int y1, uint32_t color);
    void glyph(int x, int y, char c, uint32_t fg);
    void text(int x, int y, const char* s, uint32_t fg); // transparent background
    void text(int x, int y, const char* s, size_t len, uint32_t fg);
    void blit(int x, int y, const uint32_t* src, int srcW, int srcH);
};

struct FramebufferInfo {
    volatile uint8_t* base;
    uint32_t pitch, width, height;
    uint8_t  bytesPerPixel, redPos, greenPos, bluePos;
    bool     available;
};

FramebufferInfo fb_init_from_multiboot2(uint64_t mb2_addr);
void fb_present(const FramebufferInfo& fb, const Canvas& back, Rect r);

} // namespace BriansKernel
