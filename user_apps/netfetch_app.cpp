// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include <stdint.h>

extern "C" {
__declspec(dllimport) void __stdcall WriteConsoleText(const char* text);
__declspec(dllimport) uint64_t __stdcall GetSystemTicks();
__declspec(dllimport) uint32_t __stdcall ReadFat32File(const char* name83, void* buf, uint32_t maxLen);
__declspec(dllimport) uint32_t __stdcall WriteFat32File(const char* name83, const void* buf, uint32_t len);
__declspec(dllimport) uint32_t __stdcall DnsLookupHost(const char* hostname, uint8_t outIp[4]);
__declspec(dllimport) uint32_t __stdcall HttpGetHost(const char* hostname);
[[noreturn]] __declspec(dllimport) void __stdcall ExitProcess(uint32_t exitCode);
}

static void append_str(char* dst, size_t& pos, const char* src) {
    for (size_t i = 0; src[i] != '\0' && pos < 230; ++i) {
        dst[pos++] = src[i];
    }
}

static void append_u32(char* dst, size_t& pos, uint32_t val) {
    char tmp[16];
    int idx = 0;
    if (val == 0) {
        if (pos < 230) dst[pos++] = '0';
        return;
    }
    while (val > 0 && idx < 15) {
        tmp[idx++] = static_cast<char>('0' + (val % 10));
        val /= 10;
    }
    while (idx > 0 && pos < 230) {
        dst[pos++] = tmp[--idx];
    }
}

extern "C" void* memset(void* dst, int val, size_t len) {
    auto* p = static_cast<uint8_t*>(dst);
    for (size_t i = 0; i < len; ++i) p[i] = static_cast<uint8_t>(val);
    return dst;
}

extern "C" void mainCRTStartup() {
    WriteConsoleText("\n[NETFETCH.EXE] Ring-3 User-Mode Network + FAT32 App\n");
    WriteConsoleText("[NETFETCH.EXE] Calling SYSCALL #5 DnsLookupHost(\"example.com\")...\n");

    uint8_t ip[4] = {0, 0, 0, 0};
    uint32_t ok = DnsLookupHost("example.com", ip);

    char logBuf[256];
    size_t pos = 0;
    if (ok) {
        append_str(logBuf, pos, "NETFETCH.EXE resolved example.com -> ");
        for (int i = 0; i < 4; ++i) {
            append_u32(logBuf, pos, ip[i]);
            if (i < 3) append_str(logBuf, pos, ".");
        }
        append_str(logBuf, pos, "\n");
    } else {
        append_str(logBuf, pos, "NETFETCH.EXE DNS lookup fallback (NIC offline/timeout)\n");
    }
    logBuf[pos] = '\0';

    WriteConsoleText("[NETFETCH.EXE] Writing result to FAT32 NETLOG.TXT via SYSCALL #4...\n");
    WriteFat32File("NETLOG.TXT", logBuf, static_cast<uint32_t>(pos));

    char verifyBuf[256] = {};
    uint32_t readBytes = ReadFat32File("NETLOG.TXT", verifyBuf, 250);
    if (readBytes > 0) {
        verifyBuf[readBytes] = '\0';
        WriteConsoleText("[NETFETCH.EXE] Verified FAT32 Readback: ");
        WriteConsoleText(verifyBuf);
    }

    ExitProcess(0);
}
