// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include "brians_abi.hpp"

namespace BriansKernel {

using BriansAbi::WallClock;
WallClock rtc_now(); // the machine's CMOS clock, exactly as the firmware keeps it

} // namespace BriansKernel
