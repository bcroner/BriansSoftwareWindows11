#pragma once

#include <cstdint>

namespace bswin {

void net_bridge_init();
void net_bridge_poll();
bool net_nslookup(const char* hostname, char* out_ip_str);
int  net_http_get(const char* host, const char* path, char* out_body, int max_body);

} // namespace bswin
