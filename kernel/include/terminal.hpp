// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include "framebuffer.hpp"
#include "keyboard.hpp"
#include <stddef.h>
#include <stdint.h>

namespace BriansKernel {

constexpr int TERM_COLS = 80;
constexpr int TERM_ROWS = 24;

// Text output. Everything is mirrored to the COM1 serial port.
void console_putchar(char c);
void console_print(const char* str);
void console_write(const char* buf, size_t len);
void console_print_u64(uint64_t v, size_t width = 0, char pad = ' ');
void console_clear();

// Line input with editing and history. Blocks the calling task. Returns the
// length including the final '\n', or 0 when the wait was interrupted.
size_t terminal_read_line(char* buf, size_t cap);
void   terminal_key(const KeyEvent& e);
void   terminal_serial_input(char c);
void   terminal_type(const char* text); // as if typed: "dhcp\n"
void   terminal_scroll(int lines);
// The program Ctrl+C stops; 0 when the shell itself is in front.
void   terminal_set_foreground(uint32_t pid);
void   terminal_render(Canvas& cv, int x, int y, bool focused);

} // namespace BriansKernel
