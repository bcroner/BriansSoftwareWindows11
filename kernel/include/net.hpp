// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stddef.h>
#include <stdint.h>

namespace BriansKernel {

struct HttpResult {
    bool        ok;
    uint32_t    status;
    size_t      bodyBytes;
    bool        truncated; // the body was larger than the buffer
    const char* error;     // set when !ok
};

bool net_init();
bool net_is_ready();
void net_print_info();
void net_print_ip(const uint8_t ip[4]);
bool net_dhcp_discover();
bool net_dns_lookup(const char* hostname, uint8_t outIp[4]);
void net_ping(const char* host); // null pings the gateway
HttpResult net_http_get(const char* url, uint8_t* body, size_t cap); // http:// only

} // namespace BriansKernel
