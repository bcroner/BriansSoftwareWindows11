// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "WinNetBridge.hpp"

#include <arpa/inet.h>
#include <cstring>
#include <netdb.h>
#include <string>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

namespace {

bool g_attached = false;

#ifdef MSG_NOSIGNAL
constexpr int SEND_FLAGS = MSG_NOSIGNAL;
#else
constexpr int SEND_FLAGS = 0;
#endif

// BriansSoftwareNet copies names into fixed buffers without checking their
// length, so anything it could not hold is refused here.
bool fits_shared_stack(const char* host, const char* path) {
    size_t hostLen = std::strlen(host);
    if (hostLen == 0 || hostLen > 253 || hostLen + std::strlen(path) > 380) return false;
    size_t label = 0;
    for (const char* p = host; *p; ++p) {
        label = *p == '.' ? 0 : label + 1;
        if (label > 63 || (*p == '.' && (p == host || p[1] == '.'))) return false;
    }
    return true;
}

bool sane(const char* s) { // no spaces or control characters: they would split the request
    for (; *s; ++s) if (static_cast<unsigned char>(*s) <= ' ' || *s == 127) return false;
    return true;
}

int host_http_get(const std::string& host, const std::string& port, const char* path, char* out, int cap) {
    addrinfo hints{}, *list = nullptr;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &list) != 0) return -1;
    int fd = -1;
    for (addrinfo* a = list; a && fd < 0; a = a->ai_next) {
        fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd < 0) continue;
        timeval limit{10, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit));
#ifdef SO_NOSIGPIPE // macOS: report a closed connection as an error, not a signal
        int on = 1;
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
        if (connect(fd, a->ai_addr, a->ai_addrlen) != 0) {
            close(fd);
            fd = -1;
        }
    }
    freeaddrinfo(list);
    if (fd < 0) return -1;

    std::string req = std::string("GET ") + path + " HTTP/1.0\r\nHost: " + host + (port == "80" ? "" : ":" + port) +
                      "\r\nUser-Agent: BriansSoftwareNet/1.0\r\nConnection: close\r\n\r\n";
    size_t sent = 0;
    while (sent < req.size()) {
        ssize_t n = send(fd, req.data() + sent, req.size() - sent, SEND_FLAGS);
        if (n <= 0) break;
        sent += static_cast<size_t>(n);
    }
    int total = sent == req.size() ? 0 : -1;
    while (total >= 0 && total < cap - 1) {
        ssize_t n = recv(fd, out + total, static_cast<size_t>(cap - 1 - total), 0);
        if (n < 0) total = -1;
        if (n <= 0) break;
        total += static_cast<int>(n);
    }
    close(fd);
    out[total > 0 ? total : 0] = '\0';
    return total;
}

} // namespace

namespace bswin {

void net_bridge_attach(const bs_net_nic_ops_t& nic) {
    bs_net_init(&nic);
    g_attached = true;
}

void net_bridge_detach() { g_attached = false; }

void net_bridge_poll() {
    if (g_attached) bs_net_poll();
}

bool net_nslookup(const char* hostname, char* out_ip_str) {
    if (!hostname || !out_ip_str || !fits_shared_stack(hostname, "") || !sane(hostname)) return false;
    if (g_attached) {
        uint32_t ip = 0;
        if (bs_net_dns_lookup(hostname, &ip) != 0) return false;
        bs_net_format_ip(ip, out_ip_str);
        return true;
    }
    addrinfo hints{}, *list = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(hostname, nullptr, &hints, &list) != 0) return false;
    bool ok = list && inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(list->ai_addr)->sin_addr, out_ip_str, 16);
    freeaddrinfo(list);
    return ok;
}

int net_http_get(const char* host, const char* path, char* out_body, int max_body) {
    if (!host || !path || !out_body || max_body < 1) return -1;
    out_body[0] = '\0';
    if (path[0] != '/' || !fits_shared_stack(host, path) || !sane(host) || !sane(path)) return -1;
    std::string name = host, port = "80";
    size_t colon = name.find(':');
    if (colon != std::string::npos) {
        port = name.substr(colon + 1);
        name.resize(colon);
        if (port.empty() || port.find_first_not_of("0123456789") != std::string::npos) return -1;
    }
    if (!g_attached) return host_http_get(name, port, path, out_body, max_body);
    if (port != "80") return -1; // the shared stack always uses port 80
    int n = bs_net_http_get(host, path, out_body, max_body);
    return n < 0 ? -1 : n;
}

} // namespace bswin
