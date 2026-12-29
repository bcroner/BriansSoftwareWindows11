// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stdint.h>
#include <stddef.h>

namespace BriansKernel {

bool net_init();
bool net_is_ready();
void net_print_info();
void net_ping_target(const char* targetIpStr);
bool net_dhcp_discover();

} // namespace BriansKernel
