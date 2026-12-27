// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include "framebuffer.hpp"
#include <stdint.h>

namespace BriansKernel {

void mouse_init(const FramebufferInfo& fb);
void mouse_handle_irq();
void mouse_redraw_cursor();

} // namespace BriansKernel
