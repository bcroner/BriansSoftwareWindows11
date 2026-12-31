// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

// Self-checking tests for the hosted Win32 layer and the network bridge.
#include "WinNetBridge.hpp"
#include "brians_win32.h"
#include "pe_loader.hpp"

#include <arpa/inet.h>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

static int g_failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); ++g_failures; } } while (0)

static void test_files() {
    const char* name = "win32_layer_test.tmp";
    DeleteFileA(name);
    CHECK(CreateFileA(name, GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr) == INVALID_HANDLE_VALUE);
    CHECK(GetLastError() == ERROR_FILE_NOT_FOUND);
    HANDLE h = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
    DWORD n = 0;
    CHECK(WriteFile(h, "hello world", 11, &n, nullptr) && n == 11);
    CHECK(GetFileSize(h, nullptr) == 11);
    CHECK(SetFilePointer(h, -5, nullptr, FILE_END) == 6);
    char b[16] = {};
    CHECK(ReadFile(h, b, sizeof(b), &n, nullptr) && n == 5 && !std::strcmp(b, "world"));
    CHECK(ReadFile(h, b, sizeof(b), &n, nullptr) && n == 0);
    CHECK(CloseHandle(h));
    CHECK(!CloseHandle(h) && GetLastError() == ERROR_INVALID_HANDLE);
    CHECK(!WriteFile(h, "x", 1, &n, nullptr));
    CHECK(CreateFileA(name, GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr) == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_EXISTS);
    // Opening an existing file for writing must keep its contents.
    h = CreateFileA(name, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(GetFileSize(h, nullptr) == 11);
    CHECK(!ReadFile(h, b, 1, &n, nullptr));
    CloseHandle(h);
    h = CreateFileA(name, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE && GetLastError() == ERROR_ALREADY_EXISTS && GetFileSize(h, nullptr) == 0);
    CloseHandle(h);
    CHECK(DeleteFileA(name) && !DeleteFileA(name));
}

static void test_memory() {
    char* p = static_cast<char*>(VirtualAlloc(nullptr, 1 << 20, MEM_RESERVE, PAGE_READWRITE));
    CHECK(p != nullptr);
    CHECK(VirtualAlloc(p + 65536, 100, MEM_COMMIT, PAGE_READWRITE) == p + 65536);
    p[65536] = 1;
    CHECK(VirtualAlloc(p + (1 << 20), 100, MEM_COMMIT, PAGE_READWRITE) == nullptr);
    CHECK(!VirtualFree(p, 4096, MEM_RELEASE));
    CHECK(VirtualFree(p, 0, MEM_RELEASE));
    CHECK(!VirtualFree(p, 0, MEM_RELEASE));
}

static std::vector<UINT> g_seen;
static LRESULT recorder(HWND h, UINT m, WPARAM w, LPARAM l) {
    g_seen.push_back(m);
    if (m == WM_DESTROY) PostQuitMessage(42);
    return DefWindowProcA(h, m, w, l);
}

static void test_messages() {
    WNDCLASSEXA wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = recorder;
    wc.lpszClassName = "Recorder";
    CHECK(RegisterClassExA(&wc) != 0);
    CHECK(RegisterClassExA(&wc) == 0);
    CHECK(CreateWindowExA(0, "Missing", "", 0, 0, 0, 1, 1, nullptr, nullptr, nullptr, nullptr) == nullptr);
    HWND h = CreateWindowExA(0, "Recorder", "Test", 0, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
    ShowWindow(h, SW_SHOW);
    std::thread other([h] { // GetMessage must block until another thread posts
        Sleep(50);
        PostMessageA(h, WM_USER, 0, 0);
        PostMessageA(h, WM_CLOSE, 0, 0);
    });
    MSG m{};
    while (GetMessageA(&m, nullptr, 0, 0) > 0) DispatchMessageA(&m);
    other.join();
    CHECK(m.message == WM_QUIT && m.wParam == 42);
    CHECK((g_seen == std::vector<UINT>{WM_CREATE, WM_SHOWWINDOW, WM_PAINT, WM_USER, WM_CLOSE, WM_DESTROY}));
    CHECK(!PostMessageA(h, WM_USER, 0, 0));
}

static void test_pe(const char* path) {
    using BriansWin32::PELoader;
    CHECK(!PELoader::parseBuffer({}).valid);
    CHECK(!PELoader::parseFile("/nonexistent").valid);
    CHECK(!PELoader::parseFile(".").valid);
    if (!path) return;
    auto info = PELoader::parseFile(path);
    CHECK(info.valid && info.machine == 0x8664 && !info.imports.empty() && info.imports[0].dllName == "kernel32.dll");
    std::ifstream f(path, std::ios::binary);
    std::vector<uint8_t> good((std::istreambuf_iterator<char>(f)), {});
    std::mt19937 rng(5);
    for (int i = 0; i < 20000; ++i) { // damaged files must never crash the parser
        auto b = good;
        for (int k = 0; k < 4; ++k) b[rng() % b.size()] = static_cast<uint8_t>(rng());
        if (i % 4 == 0) b.resize(rng() % b.size());
        (void)PELoader::parseBuffer(b);
    }
}

// A tiny network on the far side of a virtual card: DHCP, ARP and DNS.
namespace wire {
std::vector<std::vector<uint8_t>> pending;
void put16(uint8_t* p, unsigned v) { p[0] = static_cast<uint8_t>(v >> 8); p[1] = static_cast<uint8_t>(v); }

void reply_udp(unsigned sport, unsigned dport, const std::vector<uint8_t>& data) {
    std::vector<uint8_t> f(42 + data.size());
    put16(&f[12], 0x0800);
    f[14] = 0x45;
    put16(&f[16], static_cast<unsigned>(28 + data.size()));
    f[22] = 64;
    f[23] = 17;
    put16(&f[34], sport);
    put16(&f[36], dport);
    put16(&f[38], static_cast<unsigned>(8 + data.size()));
    std::copy(data.begin(), data.end(), f.begin() + 42);
    const uint8_t from[4] = {10, 9, 8, static_cast<uint8_t>(sport == 53 ? 53 : 1)}, to[4] = {10, 9, 8, 7};
    std::copy(from, from + 4, &f[26]);
    std::copy(to, to + 4, &f[30]);
    unsigned sum = 0; // IP header checksum
    for (int i = 14; i < 34; i += 2) sum += static_cast<unsigned>(f[i] << 8 | f[i + 1]);
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    put16(&f[24], ~sum & 0xFFFF);
    pending.push_back(f);
}

int send(const void* frame, uint32_t len) {
    std::vector<uint8_t> f(static_cast<const uint8_t*>(frame), static_cast<const uint8_t*>(frame) + len);
    if (f[12] == 8 && f[13] == 6) { // ARP: every address is ours
        auto r = f;
        r[21] = 2;
        for (int i = 0; i < 6; ++i) r[22 + i] = static_cast<uint8_t>(0xA0 + i);
        std::copy(&f[38], &f[38] + 4, &r[28]);
        std::copy(&f[28], &f[28] + 4, &r[38]);
        pending.push_back(r);
    } else if (f[23] == 17 && f[37] == 67) { // DHCP
        std::vector<uint8_t> d(300);
        std::copy(&f[42], &f[42] + 240, d.begin());
        d[0] = 2;
        const uint8_t ip[4] = {10, 9, 8, 7}, opts[] = {53, 1, static_cast<uint8_t>(f[42 + 242] == 1 ? 2 : 5), 54, 4, 10, 9, 8, 1, 3, 4, 10, 9, 8, 1, 6, 4, 10, 9, 8, 53, 255};
        std::copy(ip, ip + 4, &d[16]);
        std::copy(opts, opts + sizeof(opts), &d[240]);
        reply_udp(67, 68, d);
    } else if (f[23] == 17 && f[37] == 53) { // DNS
        std::vector<uint8_t> d(f.begin() + 42, f.end());
        d[2] = 0x81;
        d[3] = 0x80;
        d[7] = 1;
        const uint8_t answer[] = {0xC0, 12, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 1, 2, 3, 4};
        d.insert(d.end(), answer, answer + sizeof(answer));
        reply_udp(53, static_cast<unsigned>((f[34] << 8) | f[35]), d);
    }
    return static_cast<int>(len);
}

int recv(void* out, uint32_t cap) {
    if (pending.empty()) return 0;
    auto f = pending.front();
    pending.erase(pending.begin());
    if (f.size() > cap) return 0;
    std::memcpy(out, f.data(), f.size());
    return static_cast<int>(f.size());
}
void mac(uint8_t m[6]) { for (int i = 0; i < 6; ++i) m[i] = static_cast<uint8_t>(2 + i); }
} // namespace wire

static void test_network() {
    char ip[16];
    CHECK(bswin::net_nslookup("127.0.0.1", ip) && !std::strcmp(ip, "127.0.0.1"));
    CHECK(!bswin::net_nslookup("", ip));
    CHECK(!bswin::net_nslookup(std::string(300, 'a').c_str(), ip));

    int srv = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(a);
    CHECK(bind(srv, reinterpret_cast<sockaddr*>(&a), len) == 0 && listen(srv, 1) == 0);
    getsockname(srv, reinterpret_cast<sockaddr*>(&a), &len);
    std::thread server([srv] {
        int c = accept(srv, nullptr, nullptr);
        char req[1024];
        ssize_t n = read(c, req, sizeof(req));
        const char r[] = "HTTP/1.0 200 OK\r\n\r\nbridge works";
        if (n > 0) n = write(c, r, sizeof(r) - 1);
        close(c);
    });
    char body[256];
    std::string host = "127.0.0.1:" + std::to_string(ntohs(a.sin_port));
    CHECK(bswin::net_http_get(host.c_str(), "/", body, sizeof(body)) > 0 && std::strstr(body, "bridge works"));
    server.join();
    close(srv);
    CHECK(bswin::net_http_get(host.c_str(), "/", body, sizeof(body)) == -1);
    CHECK(bswin::net_http_get("x", "/ HTTP/1.0\r\nEvil: 1", body, sizeof(body)) == -1);

    bs_net_nic_ops_t nic{wire::send, wire::recv, wire::mac, nullptr, nullptr};
    bswin::net_bridge_attach(nic);
    CHECK(bs_net_get_config()->dhcp_bound && bs_net_get_config()->local_ip == 0x0A090807u);
    CHECK(bswin::net_nslookup("example.com", ip) && !std::strcmp(ip, "1.2.3.4"));
    bswin::net_bridge_detach();
}

int main(int argc, char** argv) {
    test_files();
    test_memory();
    test_messages();
    test_pe(argc > 1 ? argv[1] : nullptr);
    test_network();
    std::printf(g_failures ? "%d checks failed\n" : "All Win32 layer checks passed\n", g_failures);
    return g_failures ? 1 : 0;
}
