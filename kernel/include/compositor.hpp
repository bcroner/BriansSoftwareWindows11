// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include "framebuffer.hpp"
#include <stdint.h>

namespace BriansKernel {

enum class WindowId : uint32_t {
    Terminal = 0,
    Explorer = 1
};

void compositor_init(const FramebufferInfo& fb);
void compositor_render_all();
void compositor_open_window(WindowId id);
void compositor_toggle_minimize(WindowId id);
void compositor_on_mouse_down(uint32_t x, uint32_t y);
void compositor_on_mouse_move(uint32_t x, uint32_t y, bool leftDown);
void compositor_on_mouse_up();

bool compositor_is_terminal_visible();
void compositor_get_terminal_rect(uint32_t& outX, uint32_t& outY, uint32_t& outW, uint32_t& outH);

// User-Mode Ring-3 GUI Window Syscall API
uint32_t compositor_create_user_window(const char* title, uint32_t width, uint32_t height);
void     compositor_draw_user_text(uint32_t hwnd, uint32_t x, uint32_t y, const char* text, uint32_t fgColor);
void     compositor_fill_user_rect(uint32_t hwnd, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color);

} // namespace BriansKernel
