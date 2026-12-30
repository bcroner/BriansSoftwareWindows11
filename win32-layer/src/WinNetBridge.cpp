#include "WinNetBridge.hpp"
#include "bs_net.h"
#include <cstdio>

namespace {

int win_send_frame(const void* frame, uint32_t len) {
    (void)frame;
    return static_cast<int>(len);
}

int win_recv_frame(void* out_buf, uint32_t max_len) {
    (void)out_buf;
    (void)max_len;
    return 0;
}

void win_get_mac(uint8_t mac[6]) {
    const uint8_t def[6] = {0x52, 0x54, 0x00, 0x57, 0x11, 0x01};
    for (int i = 0; i < 6; ++i) mac[i] = def[i];
}

void win_log(const char* msg) {
    std::fputs(msg, stdout);
}

} // namespace

namespace bswin {

void net_bridge_init() {
    bs_net_nic_ops_t ops{
        .send_frame = win_send_frame,
        .recv_frame = win_recv_frame,
        .get_mac    = win_get_mac,
        .log        = win_log
    };
    bs_net_init(&ops);
}

void net_bridge_poll() {
    bs_net_poll();
}

bool net_nslookup(const char* hostname, char* out_ip_str) {
    uint32_t ip = 0;
    if (bs_net_dns_lookup(hostname, &ip) != 0) return false;
    bs_net_format_ip(ip, out_ip_str);
    return true;
}

int net_http_get(const char* host, const char* path, char* out_body, int max_body) {
    return bs_net_http_get(host, path, out_body, max_body);
}

} // namespace bswin
