// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include "framebuffer.hpp"
#include <stdint.h>

namespace BriansKernel {

enum class WindowId {
    Terminal = 0,
    Explorer = 1
};

void compositor_init(const FramebufferInfo& fb);
void compositor_render_all();
void compositor_open_window(WindowId id);
void compositor_toggle_minimize(WindowId id);
bool compositor_is_terminal_visible();
void compositor_get_terminal_rect(uint32_t& outX, uint32_t& outY, uint32_t& outW, uint32_t& outH);

// Mouse drag & click handlers
void compositor_on_mouse_down(uint32_t x, uint32_t y);
void compositor_on_mouse_move(uint32_t x, uint32_t y, bool leftPressed);

} // namespace BriansKernel
