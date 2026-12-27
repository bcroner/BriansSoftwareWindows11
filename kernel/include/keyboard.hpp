// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include "framebuffer.hpp"
#include <stdint.h>

namespace BriansKernel {

void keyboard_init(const FramebufferInfo& fb);
void keyboard_handle_irq();
void desktop_handle_click(uint32_t x, uint32_t y);
void desktop_tick_timer();

void console_putchar(char c);
void console_print(const char* str);
void console_clear();
void console_redraw_buffer();

} // namespace BriansKernel
