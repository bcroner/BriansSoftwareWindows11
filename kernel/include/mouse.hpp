// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stdint.h>

namespace BriansKernel {

struct MouseEvent { int dx, dy, wheel; bool left, right; };

void mouse_init();
void mouse_handle_irq();            // interrupt context: only queues the packet
bool mouse_poll(MouseEvent& out);

} // namespace BriansKernel
