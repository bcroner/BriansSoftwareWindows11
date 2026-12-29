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
uint8_t g_gatewayIp[4] = {10, 0, 2, 2};  // QEMU SLIRP gateway IP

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

            // Set Link Up (SLU bit 6)
            mmio_write32(REG_CTRL, mmio_read32(REG_CTRL) | (1U << 6));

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

            // Allocate RX/TX descriptor rings
            g_rxDescs = static_cast<E1000RxDesc*>(pmm_alloc_page());
            g_txDescs = static_cast<E1000TxDesc*>(pmm_alloc_page());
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

            mmio_write32(REG_RDBAL, static_cast<uint32_t>(reinterpret_cast<uint64_t>(g_rxDescs) & 0xFFFFFFFF));
            mmio_write32(REG_RDBAH, 0);
            mmio_write32(REG_RDLEN, NUM_RX_DESC * sizeof(E1000RxDesc));
            mmio_write32(REG_RDH, 0);
            mmio_write32(REG_RDT, NUM_RX_DESC - 1);
            mmio_write32(REG_RCTL, (1U << 1) | (1U << 3) | (1U << 4) | (1U << 15) | (1U << 26)); // EN|UPE|MPE|BAM|SECRC

            mmio_write32(REG_TDBAL, static_cast<uint32_t>(reinterpret_cast<uint64_t>(g_txDescs) & 0xFFFFFFFF));
            mmio_write32(REG_TDBAH, 0);
            mmio_write32(REG_TDLEN, NUM_TX_DESC * sizeof(E1000TxDesc));
            mmio_write32(REG_TDH, 0);
            mmio_write32(REG_TDT, 0);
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

    uint8_t gwMac[6];
    if (!resolve_gateway_mac(gwMac)) {
        console_print("[PING] ARP resolution failed for 10.0.2.2.\n");
        return;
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

    uint16_t ipCsum = htons(internet_checksum(pkt + 14, 20));
    pkt[24] = static_cast<uint8_t>(ipCsum >> 8);
    pkt[25] = static_cast<uint8_t>(ipCsum & 0xFF);

    // ICMP Header + Payload (16 bytes @ offset 34)
    pkt[34] = 8; // Echo Request
    pkt[38] = 0x12; pkt[39] = 0x34; // Identifier
    pkt[40] = 0x00; pkt[41] = 0x01; // Sequence 1
    const char* payload = "BRIANOS!";
    for (int i = 0; i < 8; ++i) pkt[42 + i] = static_cast<uint8_t>(payload[i]);

    uint16_t icmpCsum = htons(internet_checksum(pkt + 34, 16));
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
