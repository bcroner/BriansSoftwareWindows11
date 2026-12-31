// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once

#include "bs_net.h"

namespace bswin {

// Attaches the shared BriansSoftwareNet stack to a network card. Until a card is
// attached, lookups and requests go through the host operating system's sockets.
void net_bridge_attach(const bs_net_nic_ops_t& nic);
void net_bridge_detach();
void net_bridge_poll();

// out_ip_str needs room for 16 characters.
bool net_nslookup(const char* hostname, char* out_ip_str);

// Fetches http://host[:port]path and stores the reply, headers included, as
// BriansSoftwareNet does. Always terminates out_body. Returns its length or -1.
int net_http_get(const char* host, const char* path, char* out_body, int max_body);

} // namespace bswin
