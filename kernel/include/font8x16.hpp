// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stdint.h>

namespace BriansKernel {

// Returns a pointer to 16 row bytes (8 pixels wide, MSB = left pixel) for ASCII 32..126
const uint8_t* get_glyph_8x16(char c);

} // namespace BriansKernel
