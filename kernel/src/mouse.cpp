// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "mouse.hpp"
#include "keyboard.hpp"
#include "compositor.hpp"

namespace {

BriansKernel::FramebufferInfo g_fb{};
int32_t g_mouseX = 640;
int32_t g_mouseY = 360;
int32_t g_prevX = 640;
int32_t g_prevY = 360;
bool g_prevButtons = false;

uint8_t g_packet[3];
uint8_t g_packetIdx = 0;

constexpr uint32_t CURSOR_W = 12;
constexpr uint32_t CURSOR_H = 18;
uint32_t g_savedBg[CURSOR_W * CURSOR_H];
bool g_hasSavedBg = false;

constexpr uint8_t CURSOR_BITMAP[CURSOR_H][CURSOR_W] = {
    {1,0,0,0,0,0,0,0,0,0,0,0},
    {1,1,0,0,0,0,0,0,0,0,0,0},
    {1,2,1,0,0,0,0,0,0,0,0,0},
    {1,2,2,1,0,0,0,0,0,0,0,0},
    {1,2,2,2,1,0,0,0,0,0,0,0},
    {1,2,2,2,2,1,0,0,0,0,0,0},
    {1,2,2,2,2,2,1,0,0,0,0,0},
    {1,2,2,2,2,2,2,1,0,0,0,0},
    {1,2,2,2,2,2,2,2,1,0,0,0},
    {1,2,2,2,2,2,2,2,2,1,0,0},
    {1,2,2,2,2,2,2,2,2,2,1,0},
    {1,2,2,2,2,2,2,1,1,1,1,1},
    {1,2,2,2,1,2,2,1,0,0,0,0},
    {1,2,2,1,0,1,2,2,1,0,0,0},
    {1,2,1,0,0,1,2,2,1,0,0,0},
    {1,1,0,0,0,0,1,2,2,1,0,0},
    {1,0,0,0,0,0,1,2,2,1,0,0},
    {0,0,0,0,0,0,0,1,1,0,0,0}
};

inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    asm volatile("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

inline void outb(uint16_t port, uint8_t val) {
    asm volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

void mouse_wait_write() {
    for (int i = 0; i < 100000; ++i) {
        if ((inb(0x64) & 0x02) == 0) return;
    }
}

void mouse_wait_read() {
    for (int i = 0; i < 100000; ++i) {
        if ((inb(0x64) & 0x01) != 0) return;
    }
}

void mouse_write(uint8_t val) {
    mouse_wait_write();
    outb(0x64, 0xD4);
    mouse_wait_write();
    outb(0x60, val);
}

uint8_t mouse_read() {
    mouse_wait_read();
    return inb(0x60);
}

inline uint32_t read_pixel(uint32_t x, uint32_t y) {
    if (x >= g_fb.width || y >= g_fb.height) return 0;
    volatile uint32_t* row = reinterpret_cast<volatile uint32_t*>(g_fb.addr + static_cast<uint64_t>(y) * g_fb.pitch);
    return row[x];
}

inline void write_pixel(uint32_t x, uint32_t y, uint32_t argb) {
    if (x >= g_fb.width || y >= g_fb.height) return;
    volatile uint32_t* row = reinterpret_cast<volatile uint32_t*>(g_fb.addr + static_cast<uint64_t>(y) * g_fb.pitch);
    row[x] = argb;
}

void restore_bg() {
    if (!g_fb.available || !g_hasSavedBg) return;
    for (uint32_t dy = 0; dy < CURSOR_H; ++dy) {
        for (uint32_t dx = 0; dx < CURSOR_W; ++dx) {
            write_pixel(static_cast<uint32_t>(g_prevX) + dx,
                        static_cast<uint32_t>(g_prevY) + dy,
                        g_savedBg[dy * CURSOR_W + dx]);
        }
    }
}

void draw_cursor_at(int32_t cx, int32_t cy) {
    if (!g_fb.available) return;
    for (uint32_t dy = 0; dy < CURSOR_H; ++dy) {
        for (uint32_t dx = 0; dx < CURSOR_W; ++dx) {
            g_savedBg[dy * CURSOR_W + dx] = read_pixel(static_cast<uint32_t>(cx) + dx,
                                                       static_cast<uint32_t>(cy) + dy);
            uint8_t px = CURSOR_BITMAP[dy][dx];
            if (px == 1) {
                write_pixel(static_cast<uint32_t>(cx) + dx, static_cast<uint32_t>(cy) + dy, 0xFF000000);
            } else if (px == 2) {
                write_pixel(static_cast<uint32_t>(cx) + dx, static_cast<uint32_t>(cy) + dy, 0xFFFFFFFF);
            }
        }
    }
    g_hasSavedBg = true;
    g_prevX = cx;
    g_prevY = cy;
}

} // namespace

namespace BriansKernel {

void mouse_init(const FramebufferInfo& fb) {
    g_fb = fb;
    if (fb.available) {
        g_mouseX = static_cast<int32_t>(fb.width / 2);
        g_mouseY = static_cast<int32_t>(fb.height / 2);
    }

    mouse_wait_write();
    outb(0x64, 0xA8);

    mouse_wait_write();
    outb(0x64, 0x20);
    mouse_wait_read();
    uint8_t status = (inb(0x60) | 0x02) & ~0x20;
    mouse_wait_write();
    outb(0x64, 0x60);
    mouse_wait_write();
    outb(0x60, status);

    mouse_write(0xF6);
    (void)mouse_read();
    mouse_write(0xF4);
    (void)mouse_read();

    draw_cursor_at(g_mouseX, g_mouseY);
}

void mouse_redraw_cursor() {
    g_hasSavedBg = false;
    draw_cursor_at(g_mouseX, g_mouseY);
}

void mouse_handle_irq() {
    uint8_t status = inb(0x64);
    if ((status & 0x20) == 0) return;

    uint8_t data = inb(0x60);
    if (g_packetIdx == 0 && (data & 0x08) == 0) return;

    g_packet[g_packetIdx++] = data;
    if (g_packetIdx < 3) return;
    g_packetIdx = 0;

    int32_t dx = static_cast<int8_t>(g_packet[1]);
    int32_t dy = static_cast<int8_t>(g_packet[2]);
    bool leftClick = (g_packet[0] & 0x01) != 0;

    restore_bg();

    g_mouseX += dx;
    g_mouseY -= dy;

    int32_t maxX = g_fb.available ? static_cast<int32_t>(g_fb.width - CURSOR_W) : 1260;
    int32_t maxY = g_fb.available ? static_cast<int32_t>(g_fb.height - CURSOR_H) : 700;

    if (g_mouseX < 0) g_mouseX = 0;
    if (g_mouseY < 0) g_mouseY = 0;
    if (g_mouseX > maxX) g_mouseX = maxX;
    if (g_mouseY > maxY) g_mouseY = maxY;

    if (leftClick && !g_prevButtons) {
        compositor_on_mouse_down(static_cast<uint32_t>(g_mouseX), static_cast<uint32_t>(g_mouseY));
        g_hasSavedBg = false;
    } else if (leftClick && g_prevButtons) {
        compositor_on_mouse_move(static_cast<uint32_t>(g_mouseX), static_cast<uint32_t>(g_mouseY), true);
        g_hasSavedBg = false;
    } else if (!leftClick && g_prevButtons) {
        compositor_on_mouse_move(static_cast<uint32_t>(g_mouseX), static_cast<uint32_t>(g_mouseY), false);
    }
    g_prevButtons = leftClick;

    draw_cursor_at(g_mouseX, g_mouseY);
}

} // namespace BriansKernel
