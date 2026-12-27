// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include "framebuffer.hpp"
#include <stdint.h>

namespace BriansKernel {

void keyboard_init(const FramebufferInfo& fb);
void keyboard_handle_irq();
void console_putchar(char c);
void console_print(const char* str);
void console_clear();

} // namespace BriansKernel
