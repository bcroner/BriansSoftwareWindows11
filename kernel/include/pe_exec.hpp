// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stdint.h>
#include <stddef.h>

namespace BriansKernel {

void pe_install_sample_exe();
bool pe_execute_buffer(const uint8_t* imageData, size_t imageSize);
uint32_t pe_spawn_background(const char* procName, const uint8_t* imageData, size_t imageSize);

} // namespace BriansKernel
