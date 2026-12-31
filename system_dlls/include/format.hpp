// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stddef.h>
#include <stdint.h>

namespace br {

struct Sink { void (*put)(Sink*, const char*, size_t); char* at; char* end; void* file; };

// printf-style formatting with the Microsoft length prefixes (I64, I32) as well
// as the C99 ones. Returns the full length, whatever the sink kept.
int format(Sink& out, const char* fmt, __builtin_va_list ap);
int format_to(char* buf, size_t cap, const char* fmt, __builtin_va_list ap); // always terminates

} // namespace br
