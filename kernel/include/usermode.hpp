// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stdint.h>

namespace BriansKernel {

void usermode_init();
void usermode_run_ring3_demo();
void usermode_exec_entry(uint64_t userRip, uint64_t userRsp);

} // namespace BriansKernel
