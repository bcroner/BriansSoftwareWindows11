// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stdint.h>

namespace BriansKernel {

// Windows virtual-key codes, so programs receive the values they expect.
enum : uint8_t {
    VK_BACK = 0x08, VK_TAB = 0x09, VK_RETURN = 0x0D, VK_SHIFT = 0x10, VK_CONTROL = 0x11, VK_MENU = 0x12,
    VK_CAPITAL = 0x14, VK_ESCAPE = 0x1B, VK_SPACE = 0x20, VK_PRIOR = 0x21, VK_NEXT = 0x22, VK_END = 0x23,
    VK_HOME = 0x24, VK_LEFT = 0x25, VK_UP = 0x26, VK_RIGHT = 0x27, VK_DOWN = 0x28, VK_INSERT = 0x2D,
    VK_DELETE = 0x2E, VK_LWIN = 0x5B, VK_F1 = 0x70, VK_F4 = 0x73
};

struct KeyEvent {
    uint8_t vk;
    char    ch; // 0 when the key produces no character
    bool    down, shift, ctrl, alt;
};

void keyboard_init();
void keyboard_handle_irq();         // interrupt context: only queues the scancode
bool keyboard_poll(KeyEvent& out);  // desktop task: decodes the next event

} // namespace BriansKernel
