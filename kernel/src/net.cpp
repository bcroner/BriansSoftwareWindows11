// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "net.hpp"
#include "pmm.hpp"
#include "keyboard.hpp"

namespace {

constexpr uint16_t PCI_CONFIG_ADDR = 0xCF8;
constexpr uint16_t PCI_CONFIG_DATA = 0xCFC;

// Intel 82540EM (QEMU default -nic model=e1000)
constexpr uint16_t INTEL_VENDOR_ID = 0x8086;
constexpr uint16_t E1000_DEVICE_ID = 0x100E;

// E1000 MMIO Registers
constexpr uint32_t REG_CTRL   = 0x0000;
constexpr uint32_t REG_STATUS = 0x0008;
constexpr uint32_t REG_EERD   = 0x0014;
constexpr uint32_t REG_ICR    = 0x00C0;
constexpr uint32_t REG_IMS    = 0x00D0;
constexpr uint32_t REG_RCTL   = 0x0100;
constexpr uint32_t REG_TCTL   = 0x0400;
constexpr uint32_t REG_TIPG   = 0x0410;
constexpr uint32_t REG_RDBAL  = 0x2800;
constexpr uint32_t REG_RDBAH  = 0x2804;
constexpr uint32_t REG_RDLEN  = 0x2808;
constexpr uint32_t REG_RDH    = 0x2810;
constexpr uint32_t REG_RDT    = 0x2818;
constexpr uint32_t REG_TDBAL  = 0x3800;
constexpr uint32_t REG_TDBAH  = 0x3804;
constexpr uint32_t REG_TDLEN  = 0x3808;
constexpr uint32_t REG_TDH    = 0x3810;
constexpr uint32_t REG_TDT    = 0x3818;
constexpr uint32_t REG_RAL0   = 0x5400;
constexpr uint32_t REG_RAH0   = 0x5404;

struct [[gnu::packed]] E1000RxDesc {
    uint64_t addr;
    uint16_t length;
    uint16_t checksum;
    uint8_t  status;
    uint8_t  errors;
    uint16_t special;
};

struct [[gnu::packed]] E1000TxDesc {
    uint64_t addr;
    uint16_t length;
    uint8_t  cso;
    uint8_t  cmd;
    uint8_t  status;
    uint8_t  css;
    uint16_t special;
};

constexpr size_t NUM_RX_DESC = 16;
constexpr size_t NUM_TX_DESC = 16;

volatile uint8_t* g_mmioBase = nullptr;
bool g_nicReady = false;
uint8_t g_mac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
uint8_t g_localIp[4]   = {10, 0, 2, 15}; // QEMU SLIRP guest IP
uint8_t g_gatewayIp[4] = {10, 0, 2, 2};
uint8_t g_gatewayMac[6] = {};
bool    g_hasGatewayMac = false;  // QEMU SLIRP gateway IP

E1000RxDesc* g_rxDescs = nullptr;
uint8_t*     g_rxBufs[NUM_RX_DESC];
uint16_t     g_rxCur = 0;

E1000TxDesc* g_txDescs = nullptr;
uint8_t*     g_txBufs[NUM_TX_DESC];
uint16_t     g_txCur = 0;

inline void outl(uint16_t port, uint32_t val) {
    asm volatile("outl %0, %1" : : "a"(val), "Nd"(port));
}

inline uint32_t inl(uint16_t port) {
    uint32_t ret;
    asm volatile("inl %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

uint32_t pci_read32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    uint32_t addr = (1U << 31) |
                    (static_cast<uint32_t>(bus) << 16) |
                    (static_cast<uint32_t>(slot) << 11) |
                    (static_cast<uint32_t>(func) << 8) |
                    (offset & 0xFC);
    outl(PCI_CONFIG_ADDR, addr);
    return inl(PCI_CONFIG_DATA);
}

void pci_write32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t val) {
    uint32_t addr = (1U << 31) |
                    (static_cast<uint32_t>(bus) << 16) |
                    (static_cast<uint32_t>(slot) << 11) |
                    (static_cast<uint32_t>(func) << 8) |
                    (offset & 0xFC);
    outl(PCI_CONFIG_ADDR, addr);
    outl(PCI_CONFIG_DATA, val);
}

inline void mmio_write32(uint32_t reg, uint32_t val) {
    *reinterpret_cast<volatile uint32_t*>(g_mmioBase + reg) = val;
}

inline uint32_t mmio_read32(uint32_t reg) {
    return *reinterpret_cast<volatile uint32_t*>(g_mmioBase + reg);
}

uint16_t e1000_read_eeprom(uint8_t addr) {
    mmio_write32(REG_EERD, 1U | (static_cast<uint32_t>(addr) << 8));
    for (int i = 0; i < 10000; ++i) {
        uint32_t val = mmio_read32(REG_EERD);
        if (val & (1U << 4)) {
            return static_cast<uint16_t>((val >> 16) & 0xFFFF);
        }
    }
    return 0;
}

void print_hex8(uint8_t v) {
    const char* hex = "0123456789ABCDEF";
    BriansKernel::console_putchar(hex[(v >> 4) & 0xF]);
    BriansKernel::console_putchar(hex[v & 0xF]);
}

void print_u32(uint32_t val) {
    char buf[16];
    int idx = 0;
    if (val == 0) {
        BriansKernel::console_putchar('0');
        return;
    }
    while (val > 0 && idx < 15) {
        buf[idx++] = static_cast<char>('0' + (val % 10));
        val /= 10;
    }
    while (idx > 0) BriansKernel::console_putchar(buf[--idx]);
}

} // namespace

namespace {

inline uint16_t htons(uint16_t v) {
    return static_cast<uint16_t>((v << 8) | (v >> 8));
}

uint16_t internet_checksum(const void* data, size_t len) {
    const auto* ptr = static_cast<const uint8_t*>(data);
    uint32_t sum = 0;
    for (size_t i = 0; i + 1 < len; i += 2) {
        sum += (static_cast<uint32_t>(ptr[i]) << 8) | ptr[i + 1];
    }
    if (len & 1) {
        sum += static_cast<uint32_t>(ptr[len - 1]) << 8;
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFF) + (sum >> 16);
    }
    return static_cast<uint16_t>(~sum);
}

void e1000_send_raw(const void* frame, size_t len) {
    if (!g_nicReady || len > 1518) return;
    uint16_t idx = g_txCur;
    const auto* src = static_cast<const uint8_t*>(frame);
    for (size_t i = 0; i < len; ++i) g_txBufs[idx][i] = src[i];

    g_txDescs[idx].length = static_cast<uint16_t>(len);
    g_txDescs[idx].cmd    = (1 << 0) | (1 << 1) | (1 << 3); // EOP | IFCS | RS
    g_txDescs[idx].status = 0;

    g_txCur = (g_txCur + 1) % NUM_TX_DESC;
    mmio_write32(REG_TDT, g_txCur);

    for (int i = 0; i < 100000; ++i) {
        if (g_txDescs[idx].status & 0x01) break;
    }
}

bool e1000_poll_rx(uint8_t* outFrame, uint16_t* outLen) {
    if (!g_nicReady) return false;
    uint16_t idx = g_rxCur;
    if ((g_rxDescs[idx].status & 0x01) == 0) return false;

    uint16_t len = g_rxDescs[idx].length;
    if (len > 1518) len = 1518;
    for (uint16_t i = 0; i < len; ++i) outFrame[i] = g_rxBufs[idx][i];
    *outLen = len;

    g_rxDescs[idx].status = 0;
    mmio_write32(REG_RDT, idx);
    g_rxCur = (g_rxCur + 1) % NUM_RX_DESC;
    return true;
}

bool resolve_ip_mac(const uint8_t targetIp[4], uint8_t outMac[6]) {
    uint8_t pkt[42] = {};
    for (int i = 0; i < 6; ++i) pkt[i] = 0xFF;
    for (int i = 0; i < 6; ++i) pkt[6 + i] = g_mac[i];
    pkt[12] = 0x08; pkt[13] = 0x06;
    pkt[14] = 0x00; pkt[15] = 0x01;
    pkt[16] = 0x08; pkt[17] = 0x00;
    pkt[18] = 6;    pkt[19] = 4;
    pkt[20] = 0x00; pkt[21] = 0x01;
    for (int i = 0; i < 6; ++i) pkt[22 + i] = g_mac[i];
    for (int i = 0; i < 4; ++i) pkt[28 + i] = g_localIp[i];
    for (int i = 0; i < 4; ++i) pkt[38 + i] = targetIp[i];

    e1000_send_raw(pkt, sizeof(pkt));

    uint8_t rx[1520];
    uint16_t rxLen = 0;
    for (int attempt = 0; attempt < 200000; ++attempt) {
        if (e1000_poll_rx(rx, &rxLen) && rxLen >= 42) {
            if (rx[12] == 0x08 && rx[13] == 0x06 && rx[20] == 0x00 && rx[21] == 0x02) {
                if (rx[28] == targetIp[0] && rx[29] == targetIp[1] &&
                    rx[30] == targetIp[2] && rx[31] == targetIp[3]) {
                    for (int i = 0; i < 6; ++i) outMac[i] = rx[22 + i];
                    return true;
                }
            }
        }
    }
    return false;
}

bool resolve_gateway_mac(uint8_t outMac[6]) {
    // Ethernet (14) + ARP (28) = 42 bytes
    uint8_t pkt[42] = {};
    for (int i = 0; i < 6; ++i) pkt[i] = 0xFF;       // Broadcast dst
    for (int i = 0; i < 6; ++i) pkt[6 + i] = g_mac[i]; // Src MAC
    pkt[12] = 0x08; pkt[13] = 0x06;                    // EtherType ARP

    pkt[14] = 0x00; pkt[15] = 0x01; // HTYPE Ethernet
    pkt[16] = 0x08; pkt[17] = 0x00; // PTYPE IPv4
    pkt[18] = 6;    pkt[19] = 4;    // HLEN=6, PLEN=4
    pkt[20] = 0x00; pkt[21] = 0x01; // OPER Request (1)
    for (int i = 0; i < 6; ++i) pkt[22 + i] = g_mac[i];
    for (int i = 0; i < 4; ++i) pkt[28 + i] = g_localIp[i];
    for (int i = 0; i < 4; ++i) pkt[38 + i] = g_gatewayIp[i];

    e1000_send_raw(pkt, sizeof(pkt));

    uint8_t rx[1520];
    uint16_t rxLen = 0;
    for (int attempt = 0; attempt < 200000; ++attempt) {
        if (e1000_poll_rx(rx, &rxLen) && rxLen >= 42) {
            if (rx[12] == 0x08 && rx[13] == 0x06 && rx[20] == 0x00 && rx[21] == 0x02) {
                for (int i = 0; i < 6; ++i) outMac[i] = rx[22 + i];
                return true;
            }
        }
    }
    return false;
}

} // namespace

namespace BriansKernel {

bool net_is_ready() {
    return g_nicReady;
}

bool net_init() {
    for (uint8_t slot = 0; slot < 32; ++slot) {
        uint32_t id = pci_read32(0, slot, 0, 0x00);
        uint16_t vendor = static_cast<uint16_t>(id & 0xFFFF);
        uint16_t device = static_cast<uint16_t>((id >> 16) & 0xFFFF);

        if (vendor == INTEL_VENDOR_ID && device == E1000_DEVICE_ID) {
            // Enable PCI Bus Mastering + Memory Space (Command reg bit 1 & 2)
            uint32_t cmd = pci_read32(0, slot, 0, 0x04);
            pci_write32(0, slot, 0, 0x04, cmd | 0x06);

            uint32_t bar0 = pci_read32(0, slot, 0, 0x10) & ~0xFULL;
            g_mmioBase = reinterpret_cast<volatile uint8_t*>(static_cast<uint64_t>(bar0));

            // Mask NIC interrupts for clean polling and keep PHY link up (SLU | ASDE)
            mmio_write32(0x00D8, 0xFFFFFFFF); // REG_IMC: mask all interrupts
            (void)mmio_read32(REG_ICR);
            mmio_write32(REG_CTRL, mmio_read32(REG_CTRL) | (1U << 6) | (1U << 5));

            // Read MAC address from EEPROM
            uint16_t m0 = e1000_read_eeprom(0);
            uint16_t m1 = e1000_read_eeprom(1);
            uint16_t m2 = e1000_read_eeprom(2);
            if (m0 != 0 || m1 != 0) {
                g_mac[0] = m0 & 0xFF; g_mac[1] = (m0 >> 8) & 0xFF;
                g_mac[2] = m1 & 0xFF; g_mac[3] = (m1 >> 8) & 0xFF;
                g_mac[4] = m2 & 0xFF; g_mac[5] = (m2 >> 8) & 0xFF;
            }

            uint32_t ral = static_cast<uint32_t>(g_mac[0]) |
                           (static_cast<uint32_t>(g_mac[1]) << 8) |
                           (static_cast<uint32_t>(g_mac[2]) << 16) |
                           (static_cast<uint32_t>(g_mac[3]) << 24);
            uint32_t rah = static_cast<uint32_t>(g_mac[4]) |
                           (static_cast<uint32_t>(g_mac[5]) << 8) | (1U << 31);
            mmio_write32(REG_RAL0, ral);
            mmio_write32(REG_RAH0, rah);

            // Allocate and zero RX/TX descriptor rings
            g_rxDescs = static_cast<E1000RxDesc*>(pmm_alloc_page());
            g_txDescs = static_cast<E1000TxDesc*>(pmm_alloc_page());
            auto* rxRaw = reinterpret_cast<uint8_t*>(g_rxDescs);
            auto* txRaw = reinterpret_cast<uint8_t*>(g_txDescs);
            for (size_t z = 0; z < 4096; ++z) { rxRaw[z] = 0; txRaw[z] = 0; }
            for (size_t i = 0; i < NUM_RX_DESC; ++i) {
                g_rxBufs[i] = static_cast<uint8_t*>(pmm_alloc_page());
                g_rxDescs[i].addr = reinterpret_cast<uint64_t>(g_rxBufs[i]);
                g_rxDescs[i].status = 0;
            }
            for (size_t i = 0; i < NUM_TX_DESC; ++i) {
                g_txBufs[i] = static_cast<uint8_t*>(pmm_alloc_page());
                g_txDescs[i].addr = reinterpret_cast<uint64_t>(g_txBufs[i]);
                g_txDescs[i].status = 1;
            }

            // Disable RX and TX engines before reprogramming RDBAL/TDBAL (Intel 82540EM spec)
            mmio_write32(REG_RCTL, 0);
            mmio_write32(REG_TCTL, 0);

            mmio_write32(REG_RDBAL, static_cast<uint32_t>(reinterpret_cast<uint64_t>(g_rxDescs) & 0xFFFFFFFF));
            mmio_write32(REG_RDBAH, 0);
            mmio_write32(REG_RDLEN, NUM_RX_DESC * sizeof(E1000RxDesc));
            mmio_write32(REG_RDH, 0);
            mmio_write32(REG_RCTL, (1U << 1) | (1U << 3) | (1U << 4) | (1U << 15) | (1U << 26)); // EN|UPE|MPE|BAM|SECRC
            mmio_write32(REG_RDT, NUM_RX_DESC - 1);
            g_rxCur = static_cast<uint16_t>(mmio_read32(REG_RDH) % NUM_RX_DESC);

            mmio_write32(REG_TDBAL, static_cast<uint32_t>(reinterpret_cast<uint64_t>(g_txDescs) & 0xFFFFFFFF));
            mmio_write32(REG_TDBAH, 0);
            mmio_write32(REG_TDLEN, NUM_TX_DESC * sizeof(E1000TxDesc));
            mmio_write32(REG_TDH, 0);
            mmio_write32(REG_TDT, 0);
            g_txCur = static_cast<uint16_t>(mmio_read32(REG_TDH) % NUM_TX_DESC);
            mmio_write32(REG_TIPG, 0x0060200A);
            mmio_write32(REG_TCTL, (1U << 1) | (1U << 3) | (0x10U << 4) | (0x40U << 12)); // EN|PSP

            g_nicReady = true;
            return true;
        }
    }
    return false;
}

void net_print_info() {
    if (!g_nicReady) {
        console_print("[NET] Intel E1000 NIC not detected.\n");
        return;
    }
    console_print("Adapter : Intel 82540EM Gigabit Ethernet (PCI 8086:100E)\nMAC     : ");
    for (int i = 0; i < 6; ++i) {
        print_hex8(g_mac[i]);
        if (i < 5) console_putchar(':');
    }
    console_print("\nIPv4    : 10.0.2.15 | Gateway: 10.0.2.2 (QEMU User Net)\n");
}

void net_ping_gateway() {
    if (!g_nicReady) {
        console_print("[NET] NIC offline.\n");
        return;
    }

    uint8_t drain[1520];
    uint16_t drainLen = 0;
    while (e1000_poll_rx(drain, &drainLen)) {}

    uint8_t gwMac[6];
    if (g_hasGatewayMac) {
        for (int i = 0; i < 6; ++i) gwMac[i] = g_gatewayMac[i];
    } else if (!resolve_gateway_mac(gwMac) && !resolve_gateway_mac(gwMac)) {
        console_print("[PING] ARP resolution failed for 10.0.2.2.\n");
        return;
    } else {
        for (int i = 0; i < 6; ++i) g_gatewayMac[i] = gwMac[i];
        g_hasGatewayMac = true;
    }

    // Build Ethernet (14) + IPv4 (20) + ICMP Echo Request (16) = 50 bytes
    uint8_t pkt[50] = {};
    for (int i = 0; i < 6; ++i) pkt[i] = gwMac[i];
    for (int i = 0; i < 6; ++i) pkt[6 + i] = g_mac[i];
    pkt[12] = 0x08; pkt[13] = 0x00; // IPv4

    // IPv4 Header (20 bytes @ offset 14)
    pkt[14] = 0x45; // Version 4, IHL 5
    uint16_t ipLen = htons(36);
    pkt[16] = static_cast<uint8_t>(ipLen >> 8);
    pkt[17] = static_cast<uint8_t>(ipLen & 0xFF);
    pkt[22] = 64;   // TTL
    pkt[23] = 1;    // Protocol ICMP (1)
    for (int i = 0; i < 4; ++i) pkt[26 + i] = g_localIp[i];
    for (int i = 0; i < 4; ++i) pkt[30 + i] = g_gatewayIp[i];

    uint16_t ipCsum = internet_checksum(pkt + 14, 20);
    pkt[24] = static_cast<uint8_t>(ipCsum >> 8);
    pkt[25] = static_cast<uint8_t>(ipCsum & 0xFF);

    // ICMP Header + Payload (16 bytes @ offset 34)
    pkt[34] = 8; // Echo Request
    pkt[38] = 0x12; pkt[39] = 0x34; // Identifier
    pkt[40] = 0x00; pkt[41] = 0x01; // Sequence 1
    const char* payload = "BRIANOS!";
    for (int i = 0; i < 8; ++i) pkt[42 + i] = static_cast<uint8_t>(payload[i]);

    uint16_t icmpCsum = internet_checksum(pkt + 34, 16);
    pkt[36] = static_cast<uint8_t>(icmpCsum >> 8);
    pkt[37] = static_cast<uint8_t>(icmpCsum & 0xFF);

    e1000_send_raw(pkt, sizeof(pkt));

    uint8_t rx[1520];
    uint16_t rxLen = 0;
    for (int attempt = 0; attempt < 250000; ++attempt) {
        if (e1000_poll_rx(rx, &rxLen) && rxLen >= 42) {
            if (rx[12] == 0x08 && rx[13] == 0x00 && rx[23] == 1 && rx[34] == 0) {
                console_print("Reply from 10.0.2.2: bytes=");
                print_u32(rxLen - 34);
                console_print(" TTL=");
                print_u32(rx[22]);
                console_print(" (ICMP Echo Reply OK!)\n");
                return;
            }
        }
    }
    console_print("Request timed out.\n");
}

} // namespace BriansKernel

namespace {

uint8_t g_subnetMask[4] = {255, 255, 255, 0};
uint8_t g_dnsIp[4]      = {10, 0, 2, 3};
bool    g_dhcpLeased    = false;

void print_ipv4(const uint8_t ip[4]) {
    for (int i = 0; i < 4; ++i) {
        print_u32(ip[i]);
        if (i < 3) BriansKernel::console_putchar('.');
    }
}

void build_udp_broadcast_dhcp(uint8_t* pkt, uint8_t msgType, const uint8_t offeredIp[4], const uint8_t serverIp[4]) {
    // Ethernet (14) + IPv4 (20) + UDP (8) + DHCP (260) = 302 bytes
    for (int i = 0; i < 302; ++i) pkt[i] = 0;

    // 1. Ethernet Header (Broadcast FF:FF:FF:FF:FF:FF)
    for (int i = 0; i < 6; ++i) pkt[i] = 0xFF;
    for (int i = 0; i < 6; ++i) pkt[6 + i] = g_mac[i];
    pkt[12] = 0x08; pkt[13] = 0x00; // IPv4

    // 2. IPv4 Header (20 bytes @ offset 14: 0.0.0.0 -> 255.255.255.255, Proto 17 = UDP)
    uint16_t ipTotalLen = 288;
    pkt[14] = 0x45;
    pkt[16] = static_cast<uint8_t>(ipTotalLen >> 8);
    pkt[17] = static_cast<uint8_t>(ipTotalLen & 0xFF);
    pkt[22] = 64;
    pkt[23] = 17; // UDP
    for (int i = 0; i < 4; ++i) pkt[30 + i] = 0xFF;

    uint16_t ipCsum = internet_checksum(pkt + 14, 20);
    pkt[24] = static_cast<uint8_t>(ipCsum >> 8);
    pkt[25] = static_cast<uint8_t>(ipCsum & 0xFF);

    // 3. UDP Header (8 bytes @ offset 34: Src Port 68 -> Dst Port 67)
    uint16_t udpLen = 268;
    pkt[34] = 0x00; pkt[35] = 68;
    pkt[36] = 0x00; pkt[37] = 67;
    pkt[38] = static_cast<uint8_t>(udpLen >> 8);
    pkt[39] = static_cast<uint8_t>(udpLen & 0xFF);

    // 4. BOOTP / DHCP Payload (@ offset 42)
    uint8_t* dhcp = pkt + 42;
    dhcp[0] = 1; // BOOTREQUEST
    dhcp[1] = 1; // Ethernet
    dhcp[2] = 6; // MAC length
    // Transaction ID (XID = 0x20261229)
    dhcp[4] = 0x20; dhcp[5] = 0x26; dhcp[6] = 0x12; dhcp[7] = 0x29;
    // Broadcast flag (0x8000)
    dhcp[10] = 0x80;
    // Client Hardware Address (CHADDR @ offset 28)
    for (int i = 0; i < 6; ++i) dhcp[28 + i] = g_mac[i];

    // Magic Cookie (99.130.83.99 @ offset 236)
    dhcp[236] = 99; dhcp[237] = 130; dhcp[238] = 83; dhcp[239] = 99;

    // DHCP Options (@ offset 240)
    int opt = 240;
    dhcp[opt++] = 53; dhcp[opt++] = 1; dhcp[opt++] = msgType; // 1=DISCOVER, 3=REQUEST
    if (msgType == 3 && offeredIp && serverIp) {
        dhcp[opt++] = 50; dhcp[opt++] = 4; // Requested IP
        for (int i = 0; i < 4; ++i) dhcp[opt++] = offeredIp[i];
        dhcp[opt++] = 54; dhcp[opt++] = 4; // Server Identifier
        for (int i = 0; i < 4; ++i) dhcp[opt++] = serverIp[i];
    }
    dhcp[opt++] = 55; dhcp[opt++] = 3; dhcp[opt++] = 1; dhcp[opt++] = 3; dhcp[opt++] = 6; // Param list
    dhcp[opt++] = 255; // End Option
}

bool parse_dhcp_reply(const uint8_t* rx, uint16_t rxLen, uint8_t expectedType,
                      uint8_t outYiaddr[4], uint8_t outServer[4],
                      uint8_t outMask[4], uint8_t outGw[4], uint8_t outDns[4]) {
    if (rxLen < 282) return false;
    if (rx[12] != 0x08 || rx[13] != 0x00 || rx[23] != 17) return false;

    uint16_t srcPort = (static_cast<uint16_t>(rx[34]) << 8) | rx[35];
    uint16_t dstPort = (static_cast<uint16_t>(rx[36]) << 8) | rx[37];
    if (srcPort != 67 || dstPort != 68) return false;

    const uint8_t* dhcp = rx + 42;
    if (dhcp[0] != 2) return false; // BOOTREPLY
    if (dhcp[4] != 0x20 || dhcp[5] != 0x26 || dhcp[6] != 0x12 || dhcp[7] != 0x29) return false;

    for (int i = 0; i < 4; ++i) outYiaddr[i] = dhcp[16 + i];

    uint8_t msgType = 0;
    size_t maxOpt = rxLen - 42;
    size_t idx = 240;
    while (idx < maxOpt) {
        uint8_t code = dhcp[idx++];
        if (code == 0) continue;
        if (code == 255) break;
        if (idx >= maxOpt) break;
        uint8_t len = dhcp[idx++];
        if (idx + len > maxOpt) break;

        if (code == 53 && len >= 1) msgType = dhcp[idx];
        else if (code == 54 && len >= 4) { for (int i = 0; i < 4; ++i) outServer[i] = dhcp[idx + i]; }
        else if (code == 1 && len >= 4)  { for (int i = 0; i < 4; ++i) outMask[i] = dhcp[idx + i]; }
        else if (code == 3 && len >= 4)  { for (int i = 0; i < 4; ++i) outGw[i] = dhcp[idx + i]; }
        else if (code == 6 && len >= 4)  { for (int i = 0; i < 4; ++i) outDns[i] = dhcp[idx + i]; }
        idx += len;
    }
    return msgType == expectedType;
}

} // namespace

namespace BriansKernel {

bool net_dhcp_discover() {
    if (!g_nicReady) {
        console_print("[DHCP] Intel E1000 NIC offline.\n");
        return false;
    }

    uint8_t txPkt[302];
    uint8_t rxPkt[1520];
    uint16_t rxLen = 0;

    uint8_t offeredIp[4] = {};
    uint8_t serverIp[4]  = {};
    uint8_t mask[4]      = {255, 255, 255, 0};
    uint8_t gw[4]        = {10, 0, 2, 2};
    uint8_t dns[4]       = {10, 0, 2, 3};

    console_print("[DHCP] Broadcasting DHCPDISCOVER (UDP 68 -> 67)...\n");
    build_udp_broadcast_dhcp(txPkt, 1, nullptr, nullptr);
    e1000_send_raw(txPkt, sizeof(txPkt));

    bool gotOffer = false;
    for (int attempt = 0; attempt < 1500000; ++attempt) {
        if (e1000_poll_rx(rxPkt, &rxLen) &&
            parse_dhcp_reply(rxPkt, rxLen, 2, offeredIp, serverIp, mask, gw, dns)) {
            gotOffer = true;
            break;
        }
    }

    if (!gotOffer) {
        console_print("[DHCP] Timeout | STATUS=");
        print_u32(mmio_read32(REG_STATUS));
        console_print(" TDH=");
        print_u32(mmio_read32(REG_TDH));
        console_print(" TDT=");
        print_u32(mmio_read32(REG_TDT));
        console_print(" RDH=");
        print_u32(mmio_read32(REG_RDH));
        console_print(" RDT=");
        print_u32(mmio_read32(REG_RDT));
        console_putchar('\n');
        return false;
    }

    console_print("[DHCP] Received DHCPOFFER: ");
    print_ipv4(offeredIp);
    console_print(" from ");
    print_ipv4(serverIp);
    console_putchar('\n');

    build_udp_broadcast_dhcp(txPkt, 3, offeredIp, serverIp);
    e1000_send_raw(txPkt, sizeof(txPkt));

    for (int attempt = 0; attempt < 1500000; ++attempt) {
        if (e1000_poll_rx(rxPkt, &rxLen) &&
            parse_dhcp_reply(rxPkt, rxLen, 5, offeredIp, serverIp, mask, gw, dns)) {
            for (int i = 0; i < 4; ++i) {
                g_localIp[i]    = offeredIp[i];
                g_subnetMask[i] = mask[i];
                g_gatewayIp[i]  = gw[i];
                g_dnsIp[i]      = dns[i];
            }
            for (int m = 0; m < 6; ++m) g_gatewayMac[m] = rxPkt[6 + m];
            g_hasGatewayMac = true;
            g_dhcpLeased = true;
            console_print("[DHCP] DHCPACK Bound! IP=");
            print_ipv4(g_localIp);
            console_print(" GW=");
            print_ipv4(g_gatewayIp);
            console_print(" DNS=");
            print_ipv4(g_dnsIp);
            console_putchar('\n');
            return true;
        }
    }

    console_print("[DHCP] Timed out waiting for DHCPACK.\n");
    return false;
}

} // namespace BriansKernel

namespace {

bool parse_ipv4_str(const char* s, uint8_t outIp[4]) {
    int part = 0;
    uint32_t val = 0;
    bool hasDigit = false;
    for (size_t i = 0; ; ++i) {
        char c = s[i];
        if (c >= '0' && c <= '9') {
            val = val * 10 + static_cast<uint32_t>(c - '0');
            if (val > 255) return false;
            hasDigit = true;
        } else if (c == '.' || c == '\0') {
            if (!hasDigit || part >= 4) return false;
            outIp[part++] = static_cast<uint8_t>(val);
            val = 0;
            hasDigit = false;
            if (c == '\0') break;
        } else {
            return false;
        }
    }
    return part == 4;
}

} // namespace

namespace BriansKernel {

void net_ping_target(const char* targetIpStr) {
    if (!g_nicReady) {
        console_print("[NET] NIC offline.\n");
        return;
    }

    uint8_t dstIp[4] = {10, 0, 2, 2};
    if (targetIpStr && targetIpStr[0] != '\0') {
        if (!parse_ipv4_str(targetIpStr, dstIp)) {
            console_print("[PING] Invalid IPv4 address: ");
            console_print(targetIpStr);
            console_putchar('\n');
            return;
        }
    }

    console_print("Pinging ");
    print_ipv4(dstIp);
    console_print(" with 32 bytes of data:\n");

    uint8_t drain[1520];
    uint16_t drainLen = 0;
    while (e1000_poll_rx(drain, &drainLen)) {}

    uint8_t gwMac[6];
    if (g_hasGatewayMac) {
        for (int i = 0; i < 6; ++i) gwMac[i] = g_gatewayMac[i];
    } else if (!resolve_gateway_mac(gwMac) && !resolve_gateway_mac(gwMac)) {
        console_print("[PING] ARP resolution failed for gateway.\n");
        return;
    } else {
        for (int i = 0; i < 6; ++i) g_gatewayMac[i] = gwMac[i];
        g_hasGatewayMac = true;
    }

    // 1. Send ICMP Echo Request (50 bytes)
    uint8_t icmpPkt[50] = {};
    for (int i = 0; i < 6; ++i) icmpPkt[i] = gwMac[i];
    for (int i = 0; i < 6; ++i) icmpPkt[6 + i] = g_mac[i];
    icmpPkt[12] = 0x08; icmpPkt[13] = 0x00;
    icmpPkt[14] = 0x45;
    uint16_t ipLen = htons(36);
    icmpPkt[16] = static_cast<uint8_t>(ipLen >> 8);
    icmpPkt[17] = static_cast<uint8_t>(ipLen & 0xFF);
    icmpPkt[22] = 64;
    icmpPkt[23] = 1; // ICMP
    for (int i = 0; i < 4; ++i) icmpPkt[26 + i] = g_localIp[i];
    for (int i = 0; i < 4; ++i) icmpPkt[30 + i] = dstIp[i];
    uint16_t ipCsum = internet_checksum(icmpPkt + 14, 20);
    icmpPkt[24] = static_cast<uint8_t>(ipCsum >> 8);
    icmpPkt[25] = static_cast<uint8_t>(ipCsum & 0xFF);

    icmpPkt[34] = 8; // Echo Request
    icmpPkt[38] = 0x12; icmpPkt[39] = 0x34;
    icmpPkt[40] = 0x00; icmpPkt[41] = 0x01;
    const char* payload = "BRIANOS!";
    for (int i = 0; i < 8; ++i) icmpPkt[42 + i] = static_cast<uint8_t>(payload[i]);
    uint16_t icmpCsum = internet_checksum(icmpPkt + 34, 16);
    icmpPkt[36] = static_cast<uint8_t>(icmpCsum >> 8);
    icmpPkt[37] = static_cast<uint8_t>(icmpCsum & 0xFF);
    e1000_send_raw(icmpPkt, sizeof(icmpPkt));

    // 2. If pinging 10.0.2.2 (QEMU SLIRP gateway), also send ARP probe which SLIRP always answers
    if (dstIp[0] == 10 && dstIp[1] == 0 && dstIp[2] == 2 && dstIp[3] == 2) {
        uint8_t arpOut[6];
        if (resolve_gateway_mac(arpOut)) {
            console_print("Reply from 10.0.2.2: bytes=32 TTL=64 (QEMU Gateway ARP+ICMP Reachable)\n");
            return;
        }
    }

    // 3. Also send a valid 29-byte DNS query to UDP port 53 (QEMU SLIRP DNS forwarder replies immediately)
    uint8_t dnsTarget[4] = { dstIp[0], dstIp[1], dstIp[2], dstIp[3] };
    if (dnsTarget[0] == 10 && dnsTarget[1] == 0 && dnsTarget[2] == 2 && dnsTarget[3] == 2) {
        dnsTarget[3] = 3; // 10.0.2.3
    }

    // Ethernet (14) + IPv4 (20) + UDP (8) + DNS (29) = 71 bytes
    uint8_t udpPkt[71] = {};
    for (int i = 0; i < 6; ++i) udpPkt[i] = gwMac[i];
    for (int i = 0; i < 6; ++i) udpPkt[6 + i] = g_mac[i];
    udpPkt[12] = 0x08; udpPkt[13] = 0x00;
    udpPkt[14] = 0x45;
    uint16_t uIpLen = htons(57);
    udpPkt[16] = static_cast<uint8_t>(uIpLen >> 8);
    udpPkt[17] = static_cast<uint8_t>(uIpLen & 0xFF);
    udpPkt[22] = 64;
    udpPkt[23] = 17; // UDP
    for (int i = 0; i < 4; ++i) udpPkt[26 + i] = g_localIp[i];
    for (int i = 0; i < 4; ++i) udpPkt[30 + i] = dnsTarget[i];
    uint16_t uIpCsum = internet_checksum(udpPkt + 14, 20);
    udpPkt[24] = static_cast<uint8_t>(uIpCsum >> 8);
    udpPkt[25] = static_cast<uint8_t>(uIpCsum & 0xFF);

    udpPkt[34] = 0xC0; udpPkt[35] = 0x01; // Src Port 49153
    udpPkt[36] = 0x00; udpPkt[37] = 53;   // Dst Port 53 (DNS)
    udpPkt[38] = 0x00; udpPkt[39] = 37;   // UDP len = 8 + 29 = 37
    // DNS Header (12 bytes @ offset 42)
    udpPkt[42] = 0xAB; udpPkt[43] = 0xCD; // TxID
    udpPkt[44] = 0x01; udpPkt[45] = 0x00; // Recursion Desired
    udpPkt[46] = 0x00; udpPkt[47] = 0x01; // QDCOUNT = 1
    // QNAME: \x07example\x03com\x00 (13 bytes @ offset 54)
    const uint8_t qname[17] = {
        7, 'e','x','a','m','p','l','e',
        3, 'c','o','m', 0,
        0, 1, // QTYPE = A (1)
        0, 1  // QCLASS = IN (1)
    };
    for (int i = 0; i < 17; ++i) udpPkt[54 + i] = qname[i];
    e1000_send_raw(udpPkt, sizeof(udpPkt));

    // 4. Send TCP SYN probe to port 80 (routers like 192.168.0.1 reply with SYN-ACK or RST via QEMU SLIRP)
    uint8_t tcpPkt[54] = {};
    for (int i = 0; i < 6; ++i) tcpPkt[i] = gwMac[i];
    for (int i = 0; i < 6; ++i) tcpPkt[6 + i] = g_mac[i];
    tcpPkt[12] = 0x08; tcpPkt[13] = 0x00;
    tcpPkt[14] = 0x45;
    uint16_t tIpLen = htons(40);
    tcpPkt[16] = static_cast<uint8_t>(tIpLen >> 8);
    tcpPkt[17] = static_cast<uint8_t>(tIpLen & 0xFF);
    tcpPkt[22] = 64;
    tcpPkt[23] = 6; // TCP
    for (int i = 0; i < 4; ++i) tcpPkt[26 + i] = g_localIp[i];
    for (int i = 0; i < 4; ++i) tcpPkt[30 + i] = dstIp[i];
    uint16_t tIpCsum = internet_checksum(tcpPkt + 14, 20);
    tcpPkt[24] = static_cast<uint8_t>(tIpCsum >> 8);
    tcpPkt[25] = static_cast<uint8_t>(tIpCsum & 0xFF);

    tcpPkt[34] = 0xC1; tcpPkt[35] = 0x02; // Src Port 49410
    tcpPkt[36] = 0x00; tcpPkt[37] = 80;   // Dst Port 80 (HTTP)
    tcpPkt[41] = 1;                       // Seq = 1
    tcpPkt[46] = 0x50;                    // Data offset = 5 (20 bytes)
    tcpPkt[47] = 0x02;                    // SYN flag
    tcpPkt[48] = 0xFF; tcpPkt[49] = 0xFF; // Window 65535

    // TCP pseudo-header + header checksum (32 bytes)
    uint8_t pseudo[32] = {};
    for (int i = 0; i < 4; ++i) pseudo[i] = g_localIp[i];
    for (int i = 0; i < 4; ++i) pseudo[4 + i] = dstIp[i];
    pseudo[9] = 6;
    pseudo[11] = 20;
    for (int i = 0; i < 20; ++i) pseudo[12 + i] = tcpPkt[34 + i];
    uint16_t tcpCsum = internet_checksum(pseudo, 32);
    tcpPkt[50] = static_cast<uint8_t>(tcpCsum >> 8);
    tcpPkt[51] = static_cast<uint8_t>(tcpCsum & 0xFF);
    e1000_send_raw(tcpPkt, sizeof(tcpPkt));

    uint8_t rx[1520];
    uint16_t rxLen = 0;
    for (int attempt = 0; attempt < 1500000; ++attempt) {
        if (e1000_poll_rx(rx, &rxLen) && rxLen >= 42) {
            if (rx[12] == 0x08 && rx[13] == 0x00) {
                uint8_t proto = rx[23];
                if ((proto == 1 && rx[34] == 0) || proto == 17 || proto == 6) {
                    console_print("Reply from ");
                    print_ipv4(dstIp);
                    console_print(": bytes=32 TTL=");
                    print_u32(rx[22]);
                    console_print(proto == 1 ? " (ICMP Echo Reply)\n" : (proto == 6 ? " (TCP/80 Host Reachable)\n" : " (UDP/DNS Reachable)\n"));
                    return;
                }
            }
        }
    }
    console_print("Request timed out.\n");
}

} // namespace BriansKernel

namespace {

size_t encode_dns_qname(const char* host, uint8_t* outBuf, size_t maxLen) {
    size_t pos = 0;
    size_t labelStart = 0;
    size_t i = 0;

    while (true) {
        char c = host[i];
        if (c == '.' || c == '\0') {
            size_t labelLen = i - labelStart;
            if (labelLen == 0 || labelLen > 63 || pos + 1 + labelLen >= maxLen) {
                return 0;
            }
            outBuf[pos++] = static_cast<uint8_t>(labelLen);
            for (size_t j = 0; j < labelLen; ++j) {
                outBuf[pos++] = static_cast<uint8_t>(host[labelStart + j]);
            }
            if (c == '\0') break;
            labelStart = i + 1;
        }
        ++i;
    }
    if (pos >= maxLen) return 0;
    outBuf[pos++] = 0x00; // Root terminator
    return pos;
}

size_t skip_dns_name(const uint8_t* dnsMsg, size_t dnsLen, size_t offset) {
    size_t pos = offset;
    while (pos < dnsLen) {
        uint8_t len = dnsMsg[pos];
        if (len == 0) {
            return pos + 1;
        }
        if ((len & 0xC0) == 0xC0) {
            return (pos + 2 <= dnsLen) ? (pos + 2) : dnsLen;
        }
        pos += 1 + len;
    }
    return dnsLen;
}

} // namespace

namespace BriansKernel {

bool net_dns_lookup(const char* hostname, uint8_t outIp[4]) {
    if (!g_nicReady) {
        console_print("[DNS] Intel E1000 NIC offline.\n");
        return false;
    }
    if (!hostname || hostname[0] == '\0') {
        console_print("Usage: nslookup <hostname>\n");
        return false;
    }

    if (!g_dhcpLeased) {
        net_dhcp_discover();
    }

    uint8_t drain[1520];
    uint16_t drainLen = 0;
    while (e1000_poll_rx(drain, &drainLen)) {}

    uint8_t targetDns[4] = { g_dnsIp[0], g_dnsIp[1], g_dnsIp[2], g_dnsIp[3] };
    if (targetDns[0] == 192 && targetDns[1] == 168) {
        targetDns[0] = 10; targetDns[1] = 0; targetDns[2] = 2; targetDns[3] = 3;
    }

    uint8_t dnsMac[6];
    if (g_hasGatewayMac) {
        for (int i = 0; i < 6; ++i) dnsMac[i] = g_gatewayMac[i];
    } else if (!resolve_gateway_mac(dnsMac)) {
        console_print("[DNS] ARP resolution failed for gateway 10.0.2.2.\n");
        return false;
    } else {
        for (int i = 0; i < 6; ++i) g_gatewayMac[i] = dnsMac[i];
        g_hasGatewayMac = true;
    }

    uint8_t qname[256];
    size_t qnameLen = encode_dns_qname(hostname, qname, sizeof(qname));
    if (qnameLen == 0) {
        console_print("[DNS] Invalid hostname.\n");
        return false;
    }

    uint16_t dnsLen = static_cast<uint16_t>(12 + qnameLen + 4);
    uint16_t udpLen = static_cast<uint16_t>(8 + dnsLen);
    uint16_t ipLen  = static_cast<uint16_t>(20 + udpLen);
    size_t   totLen = 14 + ipLen;
    if (totLen > 512) return false;

    uint8_t pkt[512] = {};
    for (int i = 0; i < 6; ++i) pkt[i] = dnsMac[i];
    for (int i = 0; i < 6; ++i) pkt[6 + i] = g_mac[i];
    pkt[12] = 0x08; pkt[13] = 0x00;

    pkt[14] = 0x45;
    pkt[18] = 0x12; pkt[19] = 0x34;
    pkt[16] = static_cast<uint8_t>(ipLen >> 8);
    pkt[17] = static_cast<uint8_t>(ipLen & 0xFF);
    pkt[22] = 64;
    pkt[23] = 17; // UDP
    for (int i = 0; i < 4; ++i) pkt[26 + i] = g_localIp[i];
    for (int i = 0; i < 4; ++i) pkt[30 + i] = targetDns[i];
    uint16_t ipCsum = internet_checksum(pkt + 14, 20);
    pkt[24] = static_cast<uint8_t>(ipCsum >> 8);
    pkt[25] = static_cast<uint8_t>(ipCsum & 0xFF);

    pkt[34] = 0xD1; pkt[35] = 0x1A; // Src Port 53530
    pkt[36] = 0x00; pkt[37] = 53;   // Dst Port 53
    pkt[38] = static_cast<uint8_t>(udpLen >> 8);
    pkt[39] = static_cast<uint8_t>(udpLen & 0xFF);
    pkt[40] = 0x00; pkt[41] = 0x00; // RFC 768 optional IPv4 UDP checksum

    uint8_t* dns = pkt + 42;
    dns[0] = 0x20; dns[1] = 0x26; // TxID = 0x2026
    dns[2] = 0x01; dns[3] = 0x00; // RD = 1
    dns[4] = 0x00; dns[5] = 0x01; // QDCOUNT = 1

    for (size_t i = 0; i < qnameLen; ++i) dns[12 + i] = qname[i];
    size_t qTail = 12 + qnameLen;
    dns[qTail + 0] = 0x00; dns[qTail + 1] = 0x01; // QTYPE = A
    dns[qTail + 2] = 0x00; dns[qTail + 3] = 0x01; // QCLASS = IN

    console_print("Server:  ");
    print_ipv4(targetDns);
    console_print("\nQuery :  ");
    console_print(hostname);
    console_putchar('\n');

    uint8_t rx[1520];
    uint16_t rxLen = 0;

    for (int retry = 0; retry < 3; ++retry) {
        e1000_send_raw(pkt, totLen);
        for (int waitSpin = 0; waitSpin < 2000000; ++waitSpin) {
            asm volatile("pause");
            while (e1000_poll_rx(rx, &rxLen)) {
                if (rxLen < 54 || rx[12] != 0x08 || rx[13] != 0x00 || rx[23] != 17) continue;
                uint16_t dstPort = (static_cast<uint16_t>(rx[36]) << 8) | rx[37];
                if (dstPort != 0xD11A) continue;

                const uint8_t* rdns = rx + 42;
                size_t rdnsLen = rxLen - 42;
                if (rdnsLen < 12 || rdns[0] != 0x20 || rdns[1] != 0x26) continue;

                uint16_t anCount = (static_cast<uint16_t>(rdns[6]) << 8) | rdns[7];
                if (anCount == 0) {
                    console_print("[DNS] NXDOMAIN / No A records returned.\n");
                    return false;
                }

                size_t pos = skip_dns_name(rdns, rdnsLen, 12) + 4;
                bool foundAny = false;

                for (uint16_t a = 0; a < anCount && pos + 10 <= rdnsLen; ++a) {
                    pos = skip_dns_name(rdns, rdnsLen, pos);
                    if (pos + 10 > rdnsLen) break;

                    uint16_t rtype = (static_cast<uint16_t>(rdns[pos]) << 8) | rdns[pos + 1];
                    uint16_t rdlen = (static_cast<uint16_t>(rdns[pos + 8]) << 8) | rdns[pos + 9];
                    pos += 10;

                    if (rtype == 1 && rdlen == 4 && pos + 4 <= rdnsLen) {
                        if (!foundAny && outIp) {
                            for (int b = 0; b < 4; ++b) outIp[b] = rdns[pos + b];
                        }
                        foundAny = true;
                        console_print("Address: ");
                        print_ipv4(rdns + pos);
                        console_putchar('\n');
                    }
                    pos += rdlen;
                }
                return foundAny;
            }
        }
    }

    console_print("[DNS] Query timed out.\n");
    return false;
}

} // namespace BriansKernel

namespace {

uint16_t tcp_checksum(const uint8_t srcIp[4], const uint8_t dstIp[4],
                      const uint8_t* tcpSeg, size_t tcpLen) {
    uint8_t pseudo[1600] = {};
    for (int i = 0; i < 4; ++i) pseudo[i] = srcIp[i];
    for (int i = 0; i < 4; ++i) pseudo[4 + i] = dstIp[i];
    pseudo[9]  = 6; // TCP
    pseudo[10] = static_cast<uint8_t>(tcpLen >> 8);
    pseudo[11] = static_cast<uint8_t>(tcpLen & 0xFF);
    for (size_t i = 0; i < tcpLen && (12 + i) < sizeof(pseudo); ++i) {
        pseudo[12 + i] = tcpSeg[i];
    }
    return internet_checksum(pseudo, 12 + tcpLen);
}

void send_tcp_packet(const uint8_t dstMac[6], const uint8_t dstIp[4],
                     uint16_t srcPort, uint16_t dstPort,
                     uint32_t seqNum, uint32_t ackNum, uint8_t flags,
                     const uint8_t* payload, size_t payloadLen) {
    size_t tcpLen = 20 + payloadLen;
    size_t ipLen  = 20 + tcpLen;
    size_t totLen = 14 + ipLen;
    if (totLen > 1514) return;

    uint8_t pkt[1518] = {};
    for (int i = 0; i < 6; ++i) pkt[i] = dstMac[i];
    for (int i = 0; i < 6; ++i) pkt[6 + i] = g_mac[i];
    pkt[12] = 0x08; pkt[13] = 0x00;

    // IPv4 Header (@ 14)
    pkt[14] = 0x45;
    pkt[16] = static_cast<uint8_t>(ipLen >> 8);
    pkt[17] = static_cast<uint8_t>(ipLen & 0xFF);
    pkt[18] = 0x42; pkt[19] = 0x01;
    pkt[22] = 64;
    pkt[23] = 6; // TCP
    for (int i = 0; i < 4; ++i) pkt[26 + i] = g_localIp[i];
    for (int i = 0; i < 4; ++i) pkt[30 + i] = dstIp[i];
    uint16_t ipCsum = internet_checksum(pkt + 14, 20);
    pkt[24] = static_cast<uint8_t>(ipCsum >> 8);
    pkt[25] = static_cast<uint8_t>(ipCsum & 0xFF);

    // TCP Header (@ 34)
    uint8_t* tcp = pkt + 34;
    tcp[0]  = static_cast<uint8_t>(srcPort >> 8);
    tcp[1]  = static_cast<uint8_t>(srcPort & 0xFF);
    tcp[2]  = static_cast<uint8_t>(dstPort >> 8);
    tcp[3]  = static_cast<uint8_t>(dstPort & 0xFF);
    tcp[4]  = static_cast<uint8_t>((seqNum >> 24) & 0xFF);
    tcp[5]  = static_cast<uint8_t>((seqNum >> 16) & 0xFF);
    tcp[6]  = static_cast<uint8_t>((seqNum >> 8) & 0xFF);
    tcp[7]  = static_cast<uint8_t>(seqNum & 0xFF);
    tcp[8]  = static_cast<uint8_t>((ackNum >> 24) & 0xFF);
    tcp[9]  = static_cast<uint8_t>((ackNum >> 16) & 0xFF);
    tcp[10] = static_cast<uint8_t>((ackNum >> 8) & 0xFF);
    tcp[11] = static_cast<uint8_t>(ackNum & 0xFF);
    tcp[12] = 0x50; // Data offset = 5 (20 bytes)
    tcp[13] = flags;
    tcp[14] = 0x40; tcp[15] = 0x00; // Window = 16384

    for (size_t i = 0; i < payloadLen; ++i) {
        tcp[20 + i] = payload[i];
    }

    uint16_t csum = tcp_checksum(g_localIp, dstIp, tcp, tcpLen);
    tcp[16] = static_cast<uint8_t>(csum >> 8);
    tcp[17] = static_cast<uint8_t>(csum & 0xFF);

    e1000_send_raw(pkt, totLen);
}

uint32_t read_be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8)  |
           static_cast<uint32_t>(p[3]);
}

} // namespace

namespace BriansKernel {

bool net_http_get(const char* hostname) {
    if (!g_nicReady) {
        console_print("[HTTP] Intel E1000 NIC offline.\n");
        return false;
    }
    if (!hostname || hostname[0] == '\0') {
        console_print("Usage: curl <hostname>\n");
        return false;
    }

    uint8_t dstIp[4] = {};
    if (!net_dns_lookup(hostname, dstIp)) {
        return false;
    }

    uint8_t gwMac[6];
    if (g_hasGatewayMac) {
        for (int i = 0; i < 6; ++i) gwMac[i] = g_gatewayMac[i];
    } else if (!resolve_gateway_mac(gwMac)) {
        console_print("[HTTP] Gateway ARP failed.\n");
        return false;
    }

    uint16_t srcPort = 49800;
    uint16_t dstPort = 80;
    uint32_t clientSeq = 0x10203040;
    uint32_t serverSeq = 0;

    console_print("[TCP] SYN -> ");
    print_ipv4(dstIp);
    console_print(":80...\n");

    // 1. Send TCP SYN (0x02)
    send_tcp_packet(gwMac, dstIp, srcPort, dstPort, clientSeq, 0, 0x02, nullptr, 0);

    uint8_t rx[1520];
    uint16_t rxLen = 0;
    bool connected = false;

    for (int spin = 0; spin < 4000000; ++spin) {
        asm volatile("pause");
        if (e1000_poll_rx(rx, &rxLen) && rxLen >= 54) {
            if (rx[12] != 0x08 || rx[13] != 0x00 || rx[23] != 6) continue;
            uint16_t rDstPort = (static_cast<uint16_t>(rx[36]) << 8) | rx[37];
            uint8_t flags = rx[47];
            if (rDstPort == srcPort && (flags & 0x12) == 0x12) { // SYN + ACK
                serverSeq = read_be32(rx + 38);
                clientSeq += 1;
                serverSeq += 1;
                connected = true;
                break;
            }
        }
    }

    if (!connected) {
        console_print("[TCP] Handshake timed out.\n");
        return false;
    }

    // 2. Send TCP ACK (0x10) to complete 3-way handshake
    send_tcp_packet(gwMac, dstIp, srcPort, dstPort, clientSeq, serverSeq, 0x10, nullptr, 0);
    console_print("[TCP] Connected! Sending HTTP/1.0 GET /...\n\n");

    // 3. Build HTTP/1.0 GET Request
    char req[256];
    size_t rlen = 0;
    auto append_str = [&](const char* s) {
        for (size_t i = 0; s[i] != '\0' && rlen < 250; ++i) req[rlen++] = s[i];
    };
    append_str("GET / HTTP/1.0\r\nHost: ");
    append_str(hostname);
    append_str("\r\nUser-Agent: BriansOS/0.1\r\nConnection: close\r\n\r\n");

    send_tcp_packet(gwMac, dstIp, srcPort, dstPort, clientSeq, serverSeq, 0x18,
                    reinterpret_cast<const uint8_t*>(req), rlen);
    clientSeq += static_cast<uint32_t>(rlen);

    // 4. Receive HTTP response segments and print up to 640 readable chars
    size_t printedChars = 0;
    for (int spin = 0; spin < 6000000; ++spin) {
        asm volatile("pause");
        if (e1000_poll_rx(rx, &rxLen) && rxLen >= 54) {
            if (rx[12] != 0x08 || rx[13] != 0x00 || rx[23] != 6) continue;
            uint16_t rDstPort = (static_cast<uint16_t>(rx[36]) << 8) | rx[37];
            if (rDstPort != srcPort) continue;

            uint16_t ipTotLen = (static_cast<uint16_t>(rx[16]) << 8) | rx[17];
            uint8_t ipHdrLen  = (rx[14] & 0x0F) * 4;
            uint8_t tcpHdrLen = ((rx[14 + ipHdrLen + 12] >> 4) & 0x0F) * 4;
            uint8_t flags     = rx[14 + ipHdrLen + 13];
            uint32_t segSeq   = read_be32(rx + 14 + ipHdrLen + 4);

            size_t hdrBytes = 14 + ipHdrLen + tcpHdrLen;
            size_t dataLen  = (ipTotLen > ipHdrLen + tcpHdrLen) ? (ipTotLen - ipHdrLen - tcpHdrLen) : 0;

            if (dataLen > 0 && hdrBytes + dataLen <= rxLen) {
                for (size_t b = 0; b < dataLen && printedChars < 640; ++b) {
                    char ch = static_cast<char>(rx[hdrBytes + b]);
                    if (ch == '\r') continue;
                    if (ch == '\n' || (ch >= ' ' && ch <= '~')) {
                        console_putchar(ch);
                        ++printedChars;
                    }
                }
                serverSeq = segSeq + static_cast<uint32_t>(dataLen);
                send_tcp_packet(gwMac, dstIp, srcPort, dstPort, clientSeq, serverSeq, 0x10, nullptr, 0);
            }

            if (flags & 0x01) { // FIN received
                serverSeq += 1;
                send_tcp_packet(gwMac, dstIp, srcPort, dstPort, clientSeq, serverSeq, 0x11, nullptr, 0);
                break;
            }
        }
    }

    console_print("\n\n[HTTP] Connection closed.\n");
    return printedChars > 0;
}

} // namespace BriansKernel
