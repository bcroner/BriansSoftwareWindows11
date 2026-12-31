// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "mouse.hpp"
#include "compositor.hpp"
#include "kutil.hpp"

namespace {

using namespace BriansKernel;

constexpr uint32_t QUEUE = 256;
MouseEvent        g_queue[QUEUE];
volatile uint32_t g_head = 0, g_tail = 0;
uint8_t g_packet[4];
uint8_t g_len = 0;
uint8_t g_packetSize = 3;

void wait_write() { for (int i = 0; i < 100000 && (inb(0x64) & 0x02); ++i) {} }
bool wait_read()  { for (int i = 0; i < 100000; ++i) if (inb(0x64) & 0x01) return true; return false; }

uint8_t send(uint8_t val) {
    wait_write();
    outb(0x64, 0xD4);
    wait_write();
    outb(0x60, val);
    return wait_read() ? inb(0x60) : 0;
}

} // namespace

namespace BriansKernel {

void mouse_init() {
    wait_write();
    outb(0x64, 0xA8); // enable the auxiliary port
    wait_write();
    outb(0x64, 0x20);
    uint8_t cfg = wait_read() ? inb(0x60) : 0x45;
    cfg = static_cast<uint8_t>((cfg | 0x43) & ~0x30); // both IRQs on, both clocks on, scancode set 1
    wait_write();
    outb(0x64, 0x60);
    wait_write();
    outb(0x60, cfg);

    send(0xF6);
    // The IntelliMouse knock: 200, 100, 80 samples per second enables the wheel.
    static constexpr uint8_t KNOCK[] = { 200, 100, 80 };
    for (uint8_t rate : KNOCK) { send(0xF3); send(rate); }
    send(0xF2);
    if (wait_read() && inb(0x60) == 3) g_packetSize = 4;
    send(0xF3);
    send(100);
    send(0xF4);
}

void mouse_handle_irq() {
    if ((inb(0x64) & 0x21) != 0x21) return;
    uint8_t data = inb(0x60);
    if (g_len == 0 && !(data & 0x08)) return; // resynchronise on a header byte
    g_packet[g_len++] = data;
    if (g_len < g_packetSize) return;
    g_len = 0;
    if (g_packet[0] & 0xC0) return; // overflow: the movement is meaningless

    MouseEvent e{};
    e.dx = g_packet[1] - ((g_packet[0] & 0x10) ? 256 : 0);
    e.dy = -(g_packet[2] - ((g_packet[0] & 0x20) ? 256 : 0));
    if (g_packetSize == 4) e.wheel = -static_cast<int8_t>(static_cast<uint8_t>(g_packet[3] << 4)) / 16;
    e.left = g_packet[0] & 0x01;
    e.right = g_packet[0] & 0x02;
    uint32_t next = (g_head + 1) % QUEUE;
    if (next != g_tail) {
        g_queue[g_head] = e;
        g_head = next;
    }
    compositor_wake();
}

bool mouse_poll(MouseEvent& out) {
    if (g_tail == g_head) return false;
    out = g_queue[g_tail];
    g_tail = (g_tail + 1) % QUEUE;
    return true;
}

} // namespace BriansKernel
