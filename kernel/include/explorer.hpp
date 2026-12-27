// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include "framebuffer.hpp"
#include <stdint.h>

namespace BriansKernel {

void explorer_open(const FramebufferInfo& fb);
void explorer_close(const FramebufferInfo& fb);
bool explorer_is_open();
bool explorer_handle_click(const FramebufferInfo& fb, uint32_t x, uint32_t y);

} // namespace BriansKernel
