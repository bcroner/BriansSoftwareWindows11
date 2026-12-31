// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "net.hpp"
#include "kutil.hpp"
#include "pmm.hpp"
#include "scheduler.hpp"
#include "terminal.hpp"

namespace {

using namespace BriansKernel;

// ---- Intel E1000 -------------------------------------------------------------

constexpr uint32_t REG_CTRL = 0x0000, REG_EERD = 0x0014, REG_ICR = 0x00C0, REG_IMC = 0x00D8;
constexpr uint32_t REG_RCTL = 0x0100, REG_TCTL = 0x0400, REG_TIPG = 0x0410;
constexpr uint32_t REG_RDBAL = 0x2800, REG_RDBAH = 0x2804, REG_RDLEN = 0x2808, REG_RDH = 0x2810, REG_RDT = 0x2818;
constexpr uint32_t REG_TDBAL = 0x3800, REG_TDBAH = 0x3804, REG_TDLEN = 0x3808, REG_TDH = 0x3810, REG_TDT = 0x3818;
constexpr uint32_t REG_MTA = 0x5200, REG_RAL0 = 0x5400, REG_RAH0 = 0x5404;

struct [[gnu::packed]] RxDesc { uint64_t addr; uint16_t length, checksum; uint8_t status, errors; uint16_t special; };
struct [[gnu::packed]] TxDesc { uint64_t addr; uint16_t length; uint8_t cso, cmd, status, css; uint16_t special; };

constexpr uint16_t RX_COUNT = 128, TX_COUNT = 16;
constexpr size_t   BUF_SIZE = 2048, MAX_FRAME = 1514;

volatile uint8_t* g_mmio = nullptr;
volatile RxDesc*  g_rx = nullptr;
volatile TxDesc*  g_tx = nullptr;
uint8_t* g_rxBuf = nullptr;
uint8_t* g_txBuf = nullptr;
uint16_t g_rxCur = 0, g_txCur = 0;
uint16_t g_deviceId = 0;
bool     g_ready = false;
uint8_t  g_mac[6];

void     reg_write(uint32_t r, uint32_t v) { *reinterpret_cast<volatile uint32_t*>(g_mmio + r) = v; }
uint32_t reg_read(uint32_t r) { return *reinterpret_cast<volatile uint32_t*>(g_mmio + r); }

uint32_t pci_addr(uint32_t bus, uint32_t slot, uint32_t off) { return 0x80000000U | (bus << 16) | (slot << 11) | off; }
uint32_t pci_read(uint32_t bus, uint32_t slot, uint32_t off) { outl(0xCF8, pci_addr(bus, slot, off)); return inl(0xCFC); }
void     pci_write(uint32_t bus, uint32_t slot, uint32_t off, uint32_t v) { outl(0xCF8, pci_addr(bus, slot, off)); outl(0xCFC, v); }

uint16_t eeprom_read(uint32_t addr) {
    reg_write(REG_EERD, 1U | (addr << 8));
    for (int i = 0; i < 100000; ++i) {
        uint32_t v = reg_read(REG_EERD);
        if (v & (1U << 4)) return static_cast<uint16_t>(v >> 16);
    }
    return 0;
}

bool send_frame(const uint8_t* frame, size_t len) {
    if (!g_ready || len > MAX_FRAME) return false;
    volatile TxDesc& d = g_tx[g_txCur];
    if (!(d.status & 1)) return false; // ring full
    uint8_t* buf = g_txBuf + g_txCur * BUF_SIZE;
    memcpy(buf, frame, len);
    if (len < 60) { memset(buf + len, 0, 60 - len); len = 60; }
    d.length = static_cast<uint16_t>(len);
    d.cmd = 0x0B; // end of packet, insert FCS, report status
    d.status = 0;
    g_txCur = static_cast<uint16_t>((g_txCur + 1) % TX_COUNT);
    asm volatile("" : : : "memory");
    reg_write(REG_TDT, g_txCur);
    for (int i = 0; i < 100000 && !(d.status & 1); ++i) asm volatile("pause");
    return true;
}

size_t recv_frame(uint8_t out[BUF_SIZE]) {
    volatile RxDesc& d = g_rx[g_rxCur];
    if (!g_ready || !(d.status & 1)) return 0;
    size_t len = (d.errors == 0 && (d.status & 2) && d.length <= MAX_FRAME) ? d.length : 0;
    if (len) memcpy(out, g_rxBuf + g_rxCur * BUF_SIZE, len);
    d.status = 0;
    reg_write(REG_RDT, g_rxCur);
    g_rxCur = static_cast<uint16_t>((g_rxCur + 1) % RX_COUNT);
    return len;
}

// ---- IPv4 ----------------------------------------------------------------------

constexpr uint8_t PROTO_ICMP = 1, PROTO_TCP = 6, PROTO_UDP = 17;

struct Ip4 {
    uint8_t b[4];
    bool operator==(const Ip4& o) const { return memcmp(b, o.b, 4) == 0; }
    bool zero() const { return !(b[0] | b[1] | b[2] | b[3]); }
};

Ip4  g_ip{}, g_mask{}, g_gateway{}, g_dns{};
bool g_leased = false;
KMutex g_lock; // one network operation at a time

struct ArpEntry { Ip4 ip; uint8_t mac[6]; bool valid; };
ArpEntry g_arp[8];
size_t   g_arpNext = 0;

uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
uint32_t be32(const uint8_t* p) { return (static_cast<uint32_t>(be16(p)) << 16) | be16(p + 2); }
void put16(uint8_t* p, uint32_t v) { p[0] = static_cast<uint8_t>(v >> 8); p[1] = static_cast<uint8_t>(v); }
void put32(uint8_t* p, uint32_t v) { put16(p, v >> 16); put16(p + 2, v & 0xFFFF); }

uint32_t sum16(const uint8_t* p, size_t len, uint32_t sum = 0) {
    for (size_t i = 0; i + 1 < len; i += 2) sum += be16(p + i);
    if (len & 1) sum += static_cast<uint32_t>(p[len - 1]) << 8;
    return sum;
}
uint16_t fold(uint32_t sum) {
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return static_cast<uint16_t>(~sum);
}
uint16_t l4_checksum(const Ip4& src, const Ip4& dst, uint8_t proto, const uint8_t* seg, size_t len) {
    return fold(sum16(seg, len, sum16(dst.b, 4, sum16(src.b, 4, proto + static_cast<uint32_t>(len)))));
}

uint32_t random32() {
    static uint64_t state = 0;
    uint32_t lo, hi;
    asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
    state = (state ^ lo ^ (static_cast<uint64_t>(hi) << 32) ^ g_mac[5]) * 6364136223846793005ULL + 1442695040888963407ULL;
    return static_cast<uint32_t>(state >> 32);
}

void arp_learn(const Ip4& ip, const uint8_t* mac) {
    if (ip.zero()) return;
    for (ArpEntry& e : g_arp) if (e.valid && e.ip == ip) { memcpy(e.mac, mac, 6); return; }
    ArpEntry& e = g_arp[g_arpNext++ % 8];
    e.ip = ip;
    memcpy(e.mac, mac, 6);
    e.valid = true;
}

void send_arp(uint16_t op, const uint8_t* dstMac, const Ip4& target) {
    uint8_t p[42] = {};
    if (op == 1) memset(p, 0xFF, 6); else memcpy(p, dstMac, 6);
    memcpy(p + 6, g_mac, 6);
    put16(p + 12, 0x0806);
    put16(p + 14, 1);
    put16(p + 16, 0x0800);
    p[18] = 6; p[19] = 4;
    put16(p + 20, op);
    memcpy(p + 22, g_mac, 6);
    memcpy(p + 28, g_ip.b, 4);
    if (op == 2) memcpy(p + 32, dstMac, 6);
    memcpy(p + 38, target.b, 4);
    send_frame(p, sizeof(p));
}

void send_ip_to_mac(const uint8_t* mac, const Ip4& src, const Ip4& dst, uint8_t proto, const uint8_t* data, size_t len) {
    uint8_t p[MAX_FRAME];
    if (len > MAX_FRAME - 34) return;
    memcpy(p, mac, 6);
    memcpy(p + 6, g_mac, 6);
    put16(p + 12, 0x0800);
    uint8_t* ip = p + 14;
    memset(ip, 0, 20);
    ip[0] = 0x45;
    put16(ip + 2, static_cast<uint32_t>(20 + len));
    static uint16_t ident = 0;
    put16(ip + 4, ++ident);
    ip[8] = 64;
    ip[9] = proto;
    memcpy(ip + 12, src.b, 4);
    memcpy(ip + 16, dst.b, 4);
    put16(ip + 10, fold(sum16(ip, 20)));
    memcpy(ip + 20, data, len);
    send_frame(p, 34 + len);
}

struct Packet {
    uint8_t  frame[BUF_SIZE];
    uint8_t  proto, ttl;
    Ip4      src;
    const uint8_t* data;
    size_t   len;
};

// Takes one frame off the ring. ARP and incoming pings are answered here.
// Returns 0 when the ring is empty, 1 when a frame was consumed, 2 when `p`
// holds a valid IPv4 packet for this machine.
int receive(Packet& p) {
    size_t n = recv_frame(p.frame);
    if (!n) return g_rx[g_rxCur].status & 1 ? 1 : 0;
    const uint8_t* f = p.frame;
    if (n >= 42 && be16(f + 12) == 0x0806) {
        Ip4 from, to;
        memcpy(from.b, f + 28, 4);
        memcpy(to.b, f + 38, 4);
        if (!g_ip.zero() && to == g_ip) {
            arp_learn(from, f + 22);
            if (be16(f + 20) == 1) send_arp(2, f + 22, from);
        }
        return 1;
    }
    if (n < 34 || be16(f + 12) != 0x0800) return 1;
    const uint8_t* ip = f + 14;
    size_t ihl = (ip[0] & 0x0F) * 4U, total = be16(ip + 2);
    if ((ip[0] >> 4) != 4 || ihl < 20 || total < ihl || total > n - 14 || fold(sum16(ip, ihl)) != 0) return 1;
    if (be16(ip + 6) & 0x3FFF) return 1; // fragments are not reassembled
    Ip4 to;
    memcpy(to.b, ip + 16, 4);
    bool broadcast = to.b[0] == 255 && to.b[1] == 255 && to.b[2] == 255 && to.b[3] == 255;
    if (!broadcast && !(to == g_ip) && !g_ip.zero()) return 1;
    p.ttl = ip[8];
    p.proto = ip[9];
    memcpy(p.src.b, ip + 12, 4);
    p.data = ip + ihl;
    p.len = total - ihl;
    if (p.proto == PROTO_ICMP && p.len >= 8 && p.len <= 1480 && p.data[0] == 8 && !broadcast) {
        uint8_t reply[1480];
        memcpy(reply, p.data, p.len);
        reply[0] = 0;
        put16(reply + 2, 0);
        put16(reply + 2, fold(sum16(reply, p.len)));
        send_ip_to_mac(f + 6, g_ip, p.src, PROTO_ICMP, reply, p.len);
        return 1;
    }
    return 2;
}

// Runs match(packet) on arriving packets until it returns true or time runs out.
template <typename F>
bool wait_packet(uint64_t ticks, F match) {
    static Packet p; // guarded by g_lock
    uint64_t start = scheduler_ticks();
    for (;;) {
        while (int kind = receive(p)) if (kind == 2 && match(p)) return true;
        if (scheduler_ticks() - start >= ticks || task_abort_requested()) return false;
        task_sleep(1);
    }
}

bool route(const Ip4& dst, uint8_t mac[6]) {
    Ip4 hop = dst;
    for (int i = 0; i < 4; ++i) if ((dst.b[i] ^ g_ip.b[i]) & g_mask.b[i]) hop = g_gateway;
    if (hop.zero()) return false;
    for (int attempt = 0; attempt < 4; ++attempt) {
        for (const ArpEntry& e : g_arp) if (e.valid && e.ip == hop) { memcpy(mac, e.mac, 6); return true; }
        if (attempt == 3) break;
        send_arp(1, nullptr, hop);
        for (int i = 0; i < 10; ++i) { // up to a second
            bool known = false;
            wait_packet(i < 5 ? 1 : TIMER_HZ / 5, [](const Packet&) { return false; });
            for (const ArpEntry& e : g_arp) known = known || (e.valid && e.ip == hop);
            if (known) break;
        }
    }
    return false;
}

void send_udp(const uint8_t* mac, const Ip4& src, const Ip4& dst, uint16_t sport, uint16_t dport, const uint8_t* data, size_t len) {
    uint8_t seg[600];
    if (len > sizeof(seg) - 8) return;
    put16(seg, sport);
    put16(seg + 2, dport);
    put16(seg + 4, static_cast<uint32_t>(8 + len));
    put16(seg + 6, 0);
    memcpy(seg + 8, data, len);
    uint16_t c = l4_checksum(src, dst, PROTO_UDP, seg, 8 + len);
    put16(seg + 6, c ? c : 0xFFFF);
    send_ip_to_mac(mac, src, dst, PROTO_UDP, seg, 8 + len);
}

const uint8_t* udp_payload(const Packet& p, uint16_t sport, uint16_t dport, size_t& len) {
    if (p.proto != PROTO_UDP || p.len < 8 || be16(p.data) != sport || be16(p.data + 2) != dport) return nullptr;
    size_t n = be16(p.data + 4);
    if (n < 8 || n > p.len) return nullptr;
    len = n - 8;
    return p.data + 8;
}

// ---- DHCP ------------------------------------------------------------------------

struct Lease { Ip4 ip, server, mask, gateway, dns; };

bool dhcp_exchange(uint32_t xid, uint8_t type, uint8_t expect, Lease& lease) {
    uint8_t m[300] = {};
    m[0] = 1; m[1] = 1; m[2] = 6;
    put32(m + 4, xid);
    put16(m + 10, 0x8000);
    memcpy(m + 28, g_mac, 6);
    put32(m + 236, 0x63825363);
    size_t o = 240;
    m[o++] = 53; m[o++] = 1; m[o++] = type;
    if (type == 3) {
        m[o++] = 50; m[o++] = 4; memcpy(m + o, lease.ip.b, 4); o += 4;
        m[o++] = 54; m[o++] = 4; memcpy(m + o, lease.server.b, 4); o += 4;
    }
    m[o++] = 55; m[o++] = 3; m[o++] = 1; m[o++] = 3; m[o++] = 6;
    m[o] = 255;

    const uint8_t all[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    const Ip4 none{}, broadcast{ { 255, 255, 255, 255 } };
    for (int attempt = 0; attempt < 4 && !task_abort_requested(); ++attempt) {
        send_udp(all, none, broadcast, 68, 67, m, sizeof(m));
        bool got = wait_packet(TIMER_HZ * 2, [&](const Packet& p) {
            size_t len;
            const uint8_t* d = udp_payload(p, 67, 68, len);
            if (!d || len < 241 || d[0] != 2 || be32(d + 4) != xid || be32(d + 236) != 0x63825363) return false;
            Lease l = lease;
            memcpy(l.ip.b, d + 16, 4);
            uint8_t kind = 0;
            for (size_t i = 240; i < len && d[i] != 255;) {
                if (d[i] == 0) { ++i; continue; }
                if (i + 1 >= len || i + 2 + d[i + 1] > len) break;
                const uint8_t* v = d + i + 2;
                uint8_t n = d[i + 1];
                if (d[i] == 53 && n >= 1) kind = v[0];
                else if (d[i] == 54 && n >= 4) memcpy(l.server.b, v, 4);
                else if (d[i] == 1 && n >= 4) memcpy(l.mask.b, v, 4);
                else if (d[i] == 3 && n >= 4) memcpy(l.gateway.b, v, 4);
                else if (d[i] == 6 && n >= 4) memcpy(l.dns.b, v, 4);
                i += 2U + n;
            }
            if (kind != expect || l.ip.zero()) return false;
            lease = l;
            return true;
        });
        if (got) return true;
    }
    return false;
}

bool configure() {
    if (!g_ready) return false;
    g_ip = {}; // accept replies to any address until the lease is ours
    g_leased = false;
    memset(g_arp, 0, sizeof(g_arp));
    Lease lease{};
    lease.mask = { { 255, 255, 255, 0 } };
    uint32_t xid = random32();
    if (!dhcp_exchange(xid, 1, 2, lease) || !dhcp_exchange(xid, 3, 5, lease)) return false;
    g_ip = lease.ip;
    g_mask = lease.mask;
    g_gateway = lease.gateway;
    g_dns = lease.dns;
    g_leased = true;
    return true;
}

bool ensure_configured() { return g_leased || configure(); }

// ---- DNS -------------------------------------------------------------------------

bool parse_ip(const char* s, Ip4& out) {
    for (int i = 0; i < 4; ++i) {
        uint32_t v = 0;
        int digits = 0;
        for (; *s >= '0' && *s <= '9' && digits < 4; ++s, ++digits) v = v * 10 + static_cast<uint32_t>(*s - '0');
        if (!digits || v > 255) return false;
        out.b[i] = static_cast<uint8_t>(v);
        if (i < 3 && *s++ != '.') return false;
    }
    return *s == '\0';
}

size_t skip_name(const uint8_t* m, size_t len, size_t pos) {
    while (pos < len) {
        uint8_t n = m[pos];
        if (n == 0) return pos + 1;
        if ((n & 0xC0) == 0xC0) return pos + 2;
        pos += 1U + n;
    }
    return len;
}

bool resolve(const char* host, Ip4& out) {
    if (parse_ip(host, out)) return true;
    if (g_dns.zero()) return false;
    uint8_t q[300] = {};
    uint16_t id = static_cast<uint16_t>(random32());
    uint16_t port = static_cast<uint16_t>(49152 + random32() % 16000);
    put16(q, id);
    q[2] = 1; // recursion desired
    q[5] = 1; // one question
    size_t o = 12;
    for (const char* s = host; *s;) {
        size_t n = 0;
        while (s[n] && s[n] != '.') ++n;
        if (n == 0 || n > 63 || o + n + 6 > 268) return false;
        q[o++] = static_cast<uint8_t>(n);
        memcpy(q + o, s, n);
        o += n;
        s += n;
        if (*s == '.') ++s;
    }
    if (o == 12) return false;
    ++o; // root label
    put16(q + o, 1);     // A
    put16(q + o + 2, 1); // IN
    o += 4;

    uint8_t mac[6];
    if (!route(g_dns, mac)) return false;
    bool answered = false, found = false;
    for (int attempt = 0; attempt < 3 && !answered && !task_abort_requested(); ++attempt) {
        send_udp(mac, g_ip, g_dns, port, 53, q, o);
        answered = wait_packet(TIMER_HZ * 3, [&](const Packet& p) {
            size_t len;
            const uint8_t* m = udp_payload(p, 53, port, len);
            if (!m || len < 12 || be16(m) != id || !(m[2] & 0x80)) return false;
            size_t pos = 12;
            for (int i = be16(m + 4); i > 0; --i) pos = skip_name(m, len, pos) + 4;
            for (int i = be16(m + 6); i > 0 && !found; --i) {
                pos = skip_name(m, len, pos);
                if (pos + 10 > len) break;
                uint16_t type = be16(m + pos), size = be16(m + pos + 8);
                pos += 10;
                if (pos + size > len) break;
                if (type == 1 && size == 4) { memcpy(out.b, m + pos, 4); found = true; }
                pos += size;
            }
            return true;
        });
    }
    return found;
}

// ---- TCP client --------------------------------------------------------------------

constexpr uint8_t FIN = 0x01, SYN = 0x02, RST = 0x04, PSH = 0x08, ACK = 0x10;

struct TcpConn {
    uint8_t  mac[6];
    Ip4      peer;
    uint16_t sport, dport;
    uint32_t snd, rcv;
};

void tcp_send(const TcpConn& c, uint32_t seq, uint8_t flags, const uint8_t* data = nullptr, size_t len = 0) {
    uint8_t seg[1480] = {};
    size_t hdr = flags & SYN ? 24 : 20;
    if (hdr + len > sizeof(seg)) return;
    put16(seg, c.sport);
    put16(seg + 2, c.dport);
    put32(seg + 4, seq);
    put32(seg + 8, flags & ACK ? c.rcv : 0);
    seg[12] = static_cast<uint8_t>((hdr / 4) << 4);
    seg[13] = flags;
    put16(seg + 14, 32768);
    if (flags & SYN) { seg[20] = 2; seg[21] = 4; put16(seg + 22, 1460); }
    memcpy(seg + hdr, data, len);
    put16(seg + 16, l4_checksum(g_ip, c.peer, PROTO_TCP, seg, hdr + len));
    send_ip_to_mac(c.mac, g_ip, c.peer, PROTO_TCP, seg, hdr + len);
}

struct Segment { uint32_t seq, ack; uint8_t flags; const uint8_t* data; size_t len; };

bool tcp_parse(const TcpConn& c, const Packet& p, Segment& s) {
    if (p.proto != PROTO_TCP || p.len < 20 || !(p.src == c.peer)) return false;
    if (be16(p.data) != c.dport || be16(p.data + 2) != c.sport) return false;
    size_t hdr = static_cast<size_t>(p.data[12] >> 4) * 4;
    if (hdr < 20 || hdr > p.len || l4_checksum(p.src, g_ip, PROTO_TCP, p.data, p.len) != 0) return false;
    s = { be32(p.data + 4), be32(p.data + 8), p.data[13], p.data + hdr, p.len - hdr };
    return true;
}

// ---- HTTP -----------------------------------------------------------------------------

constexpr size_t HEAD_CAP = 16384;

struct HttpParser {
    char*    head;
    size_t   headLen;
    bool     headDone, chunked, haveLength;
    uint64_t length;   // Content-Length
    uint64_t received; // body bytes seen
    uint32_t status;
    uint8_t* body;
    size_t   cap;

    const char* header(const char* name) const {
        size_t n = str_len(name);
        for (size_t i = 0; i + n < headLen; ++i) {
            if (head[i] != '\n' || !str_istarts(head + i + 1, name)) continue;
            const char* v = head + i + 1 + n;
            while (*v == ' ') ++v;
            return v;
        }
        return nullptr;
    }

    bool feed(const uint8_t* d, size_t n) { // false: the response is not HTTP
        while (n && !headDone) {
            if (headLen + 1 >= HEAD_CAP) return false;
            head[headLen++] = static_cast<char>(*d++);
            --n;
            head[headLen] = '\0';
            if (headLen < 4 || memcmp(head + headLen - 4, "\r\n\r\n", 4) != 0) continue;
            headDone = true;
            if (!str_istarts(head, "HTTP/1.") || headLen < 12) return false;
            for (int i = 9; i < 12; ++i) status = status * 10 + static_cast<uint32_t>(head[i] - '0');
            if (const char* v = header("Content-Length:")) {
                haveLength = true;
                while (*v >= '0' && *v <= '9') length = length * 10 + static_cast<uint64_t>(*v++ - '0');
            }
            if (const char* v = header("Transfer-Encoding:")) chunked = str_istarts(v, "chunked");
        }
        if (n && received < cap) memcpy(body + received, d, n < cap - received ? n : cap - received);
        received += n;
        return true;
    }
    bool complete() const { return headDone && haveLength && !chunked && received >= length; }

    size_t finish(bool& truncated) {
        size_t have = received < cap ? static_cast<size_t>(received) : cap;
        truncated = received > cap;
        if (!chunked) return have;
        size_t in = 0, out = 0; // unpack "size CRLF data CRLF ..." in place
        while (in < have) {
            size_t size = 0;
            bool digits = false;
            for (; in < have; ++in, digits = true) {
                char c = to_lower(static_cast<char>(body[in]));
                size_t v = c >= '0' && c <= '9' ? static_cast<size_t>(c - '0') : c >= 'a' && c <= 'f' ? static_cast<size_t>(c - 'a' + 10) : 16;
                if (v == 16 || size > cap) break;
                size = size * 16 + v;
            }
            while (in < have && body[in] != '\n') ++in;
            ++in;
            if (!digits || size == 0) return out;
            if (size > have - (in < have ? in : have)) { size = have - (in < have ? in : have); truncated = true; }
            memmove(body + out, body + in, size);
            out += size;
            in += size + 2;
        }
        return out;
    }
};

HttpResult http_fail(const char* why) { return { false, 0, 0, false, why }; }

HttpResult http_get(const char* url, uint8_t* body, size_t cap, char* head) {
    if (str_istarts(url, "https://")) return http_fail("https is not supported: this system has no TLS yet. Use http://.");
    if (str_istarts(url, "http://")) url += 7;
    char host[256];
    size_t n = 0;
    while (*url && *url != '/' && *url != ':' && n + 1 < sizeof(host)) host[n++] = *url++;
    host[n] = '\0';
    uint32_t port = 80;
    if (*url == ':') {
        char digits[8];
        size_t k = 0;
        for (++url; *url && *url != '/' && k + 1 < sizeof(digits); ++url) digits[k++] = *url;
        digits[k] = '\0';
        if (!parse_u32(digits, port) || port == 0 || port > 65535) return http_fail("The port number is not valid.");
    }
    if (!n || (*url && *url != '/')) return http_fail("The address is not valid.");
    for (const char* s = url; *s; ++s) if (*s <= ' ' || *s > '~') return http_fail("The address is not valid.");
    if (!ensure_configured()) return http_fail("No network connection (DHCP did not answer).");

    TcpConn c{};
    if (!resolve(host, c.peer)) return http_fail("The host name could not be resolved.");
    if (!route(c.peer, c.mac)) return http_fail("The gateway did not answer.");
    c.dport = static_cast<uint16_t>(port);
    c.sport = static_cast<uint16_t>(49152 + random32() % 16000);
    uint32_t isn = random32();

    bool open = false, refused = false;
    for (int attempt = 0; attempt < 4 && !open && !refused && !task_abort_requested(); ++attempt) {
        tcp_send(c, isn, SYN);
        open = wait_packet(TIMER_HZ << attempt, [&](const Packet& p) {
            Segment s;
            if (!tcp_parse(c, p, s) || !(s.flags & ACK) || s.ack != isn + 1) return false;
            if (s.flags & RST) { refused = true; return true; }
            if (!(s.flags & SYN)) return false;
            c.rcv = s.seq + 1;
            return true;
        }) && !refused;
    }
    if (refused) return http_fail("The server refused the connection.");
    if (!open) return http_fail("The server did not answer.");
    c.snd = isn + 1;
    tcp_send(c, c.snd, ACK);

    char req[1400];
    req[0] = '\0';
    const char* parts[] = { "GET ", *url ? url : "/", " HTTP/1.0\r\nHost: ", host };
    for (const char* part : parts) str_cat(req, part, sizeof(req));
    if (port != 80) {
        char digits[8];
        fmt_u64(digits, port);
        str_cat(req, ":", sizeof(req));
        str_cat(req, digits, sizeof(req));
    }
    str_cat(req, "\r\nUser-Agent: BriansOS/0.2\r\nAccept: */*\r\nConnection: close\r\n\r\n", sizeof(req));
    size_t reqLen = str_len(req);
    if (reqLen + 1 >= sizeof(req)) { tcp_send(c, c.snd, RST | ACK); return http_fail("The address is too long."); }

    HttpParser h{};
    h.head = head;
    h.body = body;
    h.cap = cap;
    bool acked = false, closed = false, reset = false, invalid = false;
    uint32_t reqEnd = c.snd + static_cast<uint32_t>(reqLen);
    int silent = 0;
    while (!closed && !reset && !invalid && !h.complete() && silent < 6 && !task_abort_requested()) {
        if (!acked) tcp_send(c, c.snd, PSH | ACK, reinterpret_cast<const uint8_t*>(req), reqLen);
        bool progress = wait_packet(TIMER_HZ * 3, [&](const Packet& p) {
            Segment s;
            if (!tcp_parse(c, p, s)) return false;
            if (s.flags & RST) { reset = s.seq == c.rcv; return reset; }
            if ((s.flags & ACK) && s.ack == reqEnd) acked = true;
            if (!s.len && !(s.flags & FIN)) return false;
            // Keep only what continues the stream; anything else gets a duplicate
            // ACK, which makes the sender retransmit from where we are.
            uint32_t skip = c.rcv - s.seq;
            bool fresh = skip < s.len || (skip == s.len && (s.flags & FIN));
            if (fresh) {
                invalid = !h.feed(s.data + skip, s.len - skip);
                c.rcv = s.seq + static_cast<uint32_t>(s.len);
                if (s.flags & FIN) { ++c.rcv; closed = true; }
            }
            tcp_send(c, acked ? reqEnd : c.snd, ACK);
            return fresh;
        });
        silent = progress ? 0 : silent + 1;
    }
    tcp_send(c, reqEnd, closed ? (FIN | ACK) : (RST | ACK));

    if (task_abort_requested()) return http_fail("Stopped.");
    if (invalid || (h.headDone && !h.status)) return http_fail("The server's reply is not HTTP.");
    if (!h.headDone) return http_fail(reset ? "The server closed the connection." : "The server sent no reply.");
    if (h.haveLength && h.received < h.length) return http_fail("The connection was lost part way through.");
    if (!h.haveLength && !closed) return http_fail("The connection was lost part way through.");
    HttpResult r{ true, h.status, 0, false, nullptr };
    r.bodyBytes = h.finish(r.truncated);
    return r;
}

} // namespace

namespace BriansKernel {

bool net_is_ready() { return g_ready; }

bool net_init() {
    uint32_t bus = 0, slot = 0;
    for (; bus < 256 && !g_deviceId; ++bus) {
        for (slot = 0; slot < 32; ++slot) {
            uint32_t id = pci_read(bus, slot, 0);
            if ((id & 0xFFFF) == 0x8086 && ((id >> 16) == 0x100E || (id >> 16) == 0x100F)) { // 82540EM, 82545EM
                g_deviceId = static_cast<uint16_t>(id >> 16);
                break;
            }
        }
        if (g_deviceId) break;
    }
    if (!g_deviceId) return false;

    pci_write(bus, slot, 0x04, pci_read(bus, slot, 0x04) | 0x06); // memory space, bus master
    uint32_t bar = pci_read(bus, slot, 0x10);
    if (bar & 1) return false;
    g_mmio = reinterpret_cast<volatile uint8_t*>(static_cast<uint64_t>(bar & ~0xFU));

    reg_write(REG_IMC, 0xFFFFFFFF);
    reg_write(REG_RCTL, 0);
    reg_write(REG_TCTL, 0);
    reg_write(REG_CTRL, reg_read(REG_CTRL) | (1U << 26)); // reset
    for (int i = 0; i < 100000 && (reg_read(REG_CTRL) & (1U << 26)); ++i) asm volatile("pause");
    reg_write(REG_IMC, 0xFFFFFFFF); // polled driver: no interrupts
    (void)reg_read(REG_ICR);
    reg_write(REG_CTRL, reg_read(REG_CTRL) | (1U << 6) | (1U << 5)); // set link up, auto speed

    for (uint32_t i = 0; i < 3; ++i) {
        uint16_t w = eeprom_read(i);
        g_mac[i * 2] = static_cast<uint8_t>(w);
        g_mac[i * 2 + 1] = static_cast<uint8_t>(w >> 8);
    }
    reg_write(REG_RAL0, g_mac[0] | (static_cast<uint32_t>(g_mac[1]) << 8) | (static_cast<uint32_t>(g_mac[2]) << 16) | (static_cast<uint32_t>(g_mac[3]) << 24));
    reg_write(REG_RAH0, g_mac[4] | (static_cast<uint32_t>(g_mac[5]) << 8) | (1U << 31));
    for (uint32_t i = 0; i < 128; ++i) reg_write(REG_MTA + i * 4, 0);

    auto* rings = static_cast<uint8_t*>(pmm_alloc_pages(2));
    g_rxBuf = static_cast<uint8_t*>(pmm_alloc_pages(RX_COUNT * BUF_SIZE / 4096));
    g_txBuf = static_cast<uint8_t*>(pmm_alloc_pages(TX_COUNT * BUF_SIZE / 4096));
    if (!rings || !g_rxBuf || !g_txBuf) return false;
    memset(rings, 0, 8192);
    g_rx = reinterpret_cast<volatile RxDesc*>(rings);
    g_tx = reinterpret_cast<volatile TxDesc*>(rings + 4096);
    for (uint16_t i = 0; i < RX_COUNT; ++i) g_rx[i].addr = reinterpret_cast<uint64_t>(g_rxBuf + i * BUF_SIZE);
    for (uint16_t i = 0; i < TX_COUNT; ++i) {
        g_tx[i].addr = reinterpret_cast<uint64_t>(g_txBuf + i * BUF_SIZE);
        g_tx[i].status = 1;
    }

    reg_write(REG_RDBAL, static_cast<uint32_t>(reinterpret_cast<uint64_t>(rings)));
    reg_write(REG_RDBAH, 0);
    reg_write(REG_RDLEN, RX_COUNT * sizeof(RxDesc));
    reg_write(REG_RDH, 0);
    reg_write(REG_RDT, RX_COUNT - 1);
    reg_write(REG_RCTL, (1U << 1) | (1U << 15) | (1U << 26)); // enable, broadcast, strip CRC, 2 KiB buffers
    reg_write(REG_TDBAL, static_cast<uint32_t>(reinterpret_cast<uint64_t>(rings + 4096)));
    reg_write(REG_TDBAH, 0);
    reg_write(REG_TDLEN, TX_COUNT * sizeof(TxDesc));
    reg_write(REG_TDH, 0);
    reg_write(REG_TDT, 0);
    reg_write(REG_TIPG, 0x0060200A);
    reg_write(REG_TCTL, (1U << 1) | (1U << 3) | (0x10U << 4) | (0x40U << 12));
    g_ready = true;
    return true;
}

void net_print_ip(const uint8_t ip[4]) {
    for (int i = 0; i < 4; ++i) {
        if (i) console_putchar('.');
        console_print_u64(ip[i]);
    }
}

void net_print_info() {
    if (!g_ready) { console_print("No supported network adapter (Intel E1000) was found.\n"); return; }
    console_print(g_deviceId == 0x100E ? "Adapter: Intel 82540EM Gigabit Ethernet\nMAC:     " : "Adapter: Intel 82545EM Gigabit Ethernet\nMAC:     ");
    for (int i = 0; i < 6; ++i) {
        if (i) console_putchar(':');
        console_putchar("0123456789ABCDEF"[g_mac[i] >> 4]);
        console_putchar("0123456789ABCDEF"[g_mac[i] & 15]);
    }
    if (!g_leased) { console_print("\nIPv4:    not configured. Type 'dhcp'.\n"); return; }
    console_print("\nIPv4:    "); net_print_ip(g_ip.b);
    console_print("\nMask:    "); net_print_ip(g_mask.b);
    console_print("\nGateway: "); net_print_ip(g_gateway.b);
    console_print("\nDNS:     "); net_print_ip(g_dns.b);
    console_putchar('\n');
}

bool net_dhcp_discover() {
    if (!g_ready) { net_print_info(); return false; }
    KMutexGuard guard(g_lock);
    console_print("Asking for an address...\n");
    if (!configure()) { console_print("No DHCP server answered.\n"); return false; }
    console_print("Connected. ");
    net_print_ip(g_ip.b);
    console_print(", gateway ");
    net_print_ip(g_gateway.b);
    console_print(", DNS ");
    net_print_ip(g_dns.b);
    console_putchar('\n');
    return true;
}

bool net_dns_lookup(const char* hostname, uint8_t outIp[4]) {
    KMutexGuard guard(g_lock);
    Ip4 ip;
    if (!ensure_configured() || !resolve(hostname, ip)) return false;
    memcpy(outIp, ip.b, 4);
    return true;
}

HttpResult net_http_get(const char* url, uint8_t* body, size_t cap) {
    auto* head = static_cast<char*>(kmalloc(HEAD_CAP));
    if (!head) return http_fail("Not enough memory.");
    KMutexGuard guard(g_lock);
    HttpResult r = http_get(url, body, cap, head);
    kfree(head);
    return r;
}

void net_ping(const char* host) {
    KMutexGuard guard(g_lock);
    if (!ensure_configured()) { console_print("No network connection (DHCP did not answer).\n"); return; }
    Ip4 dst = g_gateway;
    if (host && !resolve(host, dst)) { console_print("The host name could not be resolved.\n"); return; }
    uint8_t mac[6];
    if (!route(dst, mac)) { console_print("The gateway did not answer.\n"); return; }
    console_print("Pinging ");
    net_print_ip(dst.b);
    console_print(" with 32 bytes of data:\n");

    uint16_t id = static_cast<uint16_t>(random32());
    int replies = 0;
    constexpr int COUNT = 4;
    for (uint16_t seq = 1; seq <= COUNT && !task_abort_requested(); ++seq) {
        uint8_t m[40] = { 8 };
        put16(m + 4, id);
        put16(m + 6, seq);
        for (int i = 8; i < 40; ++i) m[i] = static_cast<uint8_t>('a' + (i - 8) % 23);
        put16(m + 2, fold(sum16(m, sizeof(m))));
        uint64_t sent = scheduler_ticks();
        send_ip_to_mac(mac, g_ip, dst, PROTO_ICMP, m, sizeof(m));
        bool unreachable = false;
        uint8_t ttl = 0;
        // Only an echo reply that carries our identifier and sequence number counts.
        bool got = wait_packet(TIMER_HZ * 2, [&](const Packet& p) {
            if (p.proto != PROTO_ICMP || p.len < 8 || fold(sum16(p.data, p.len)) != 0) return false;
            if (p.data[0] == 3 && p.len >= 36 && be16(p.data + 32) == id) { unreachable = true; return true; }
            ttl = p.ttl;
            return p.data[0] == 0 && p.src == dst && be16(p.data + 4) == id && be16(p.data + 6) == seq;
        });
        if (got && !unreachable) {
            ++replies;
            console_print("Reply from ");
            net_print_ip(dst.b);
            console_print(": time");
            uint64_t ms = (scheduler_ticks() - sent) * 1000 / TIMER_HZ;
            console_print(ms < 10 ? "<" : "=");
            console_print_u64(ms < 10 ? 10 : ms);
            console_print("ms TTL=");
            console_print_u64(ttl);
            console_putchar('\n');
            if (seq < COUNT) task_sleep(TIMER_HZ / 2);
        } else {
            console_print(unreachable ? "Destination unreachable.\n" : "Request timed out.\n");
        }
    }
    console_print("Replies received: ");
    console_print_u64(static_cast<uint64_t>(replies));
    console_print(" of 4\n");
}

} // namespace BriansKernel
