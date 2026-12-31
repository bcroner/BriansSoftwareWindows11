// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include "brians_abi.hpp"
#include "framebuffer.hpp"

namespace BriansKernel {

void compositor_init(const FramebufferInfo& fb);
[[noreturn]] void desktop_task(); // owns input, drawing and the taskbar
void compositor_wake();           // safe from interrupt context
void compositor_invalidate_terminal();
void compositor_flush_now();      // used by the panic screen

// Program windows. A window belongs to the process that created it.
uint32_t compositor_create_window(uint32_t pid, const char* title, int x, int y, int w, int h);
bool compositor_destroy_window(uint32_t pid, uint32_t hwnd);
void compositor_close_windows_of(uint32_t pid);
bool compositor_draw(uint32_t pid, uint32_t hwnd, const BriansAbi::DrawOp& op); // op.data must be a checked pointer
bool compositor_poll(uint32_t pid, BriansAbi::WinMsg& out);
bool compositor_window_info(uint32_t pid, uint32_t hwnd, BriansAbi::WinInfo& out);
bool compositor_set_title(uint32_t pid, uint32_t hwnd, const char* title);
bool compositor_show(uint32_t pid, uint32_t hwnd, bool visible);
bool compositor_invalidate(uint32_t pid, uint32_t hwnd); // queues WM_PAINT
bool compositor_move(uint32_t pid, uint32_t hwnd, int x, int y);

} // namespace BriansKernel
