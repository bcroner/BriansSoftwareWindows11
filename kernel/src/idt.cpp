// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "idt.hpp"
#include "keyboard.hpp"
#include "mouse.hpp"
#include "scheduler.hpp"

extern "C" {
void isr_0();  void isr_1();  void isr_2();  void isr_3();
void isr_4();  void isr_5();  void isr_6();  void isr_7();
void isr_8();  void isr_9();  void isr_10(); void isr_11();
void isr_12(); void isr_13(); void isr_14(); void isr_15();
void isr_16(); void isr_17(); void isr_18(); void isr_19();
void isr_20(); void isr_21(); void isr_22(); void isr_23();
void isr_24(); void isr_25(); void isr_26(); void isr_27();
void isr_28(); void isr_29(); void isr_30(); void isr_31();
void irq_0();  void irq_1();  void irq_12();
}

namespace {

alignas(16) BriansKernel::IDTEntry g_idt[256];
BriansKernel::IDTPointer g_idtr;

inline void outb(uint16_t port, uint8_t val) {
    asm volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

inline void io_wait() {
    outb(0x80, 0);
}

void pit_init_100hz() {
    // 1193182 Hz / 100 Hz = 11931 (0x2E9B)
    uint16_t divisor = 11931;
    outb(0x43, 0x36);
    outb(0x40, static_cast<uint8_t>(divisor & 0xFF));
    outb(0x40, static_cast<uint8_t>((divisor >> 8) & 0xFF));
}

void pic_remap() {
    outb(0x20, 0x11); io_wait();
    outb(0xA0, 0x11); io_wait();

    outb(0x21, 0x20); io_wait();
    outb(0xA1, 0x28); io_wait();

    outb(0x21, 0x04); io_wait();
    outb(0xA1, 0x02); io_wait();

    outb(0x21, 0x01); io_wait();
    outb(0xA1, 0x01); io_wait();

    // Unmask IRQ0 (Timer), IRQ1 (Keyboard), and IRQ2 (Cascade to Slave PIC) -> 0xF8
    outb(0x21, 0xF8);
    // Unmask IRQ12 (PS/2 Mouse = bit 4 on Slave PIC) -> 0xEF
    outb(0xA1, 0xEF);
}

void idt_set_gate(uint8_t num, void (*handler)(), uint8_t flags) {
    uint64_t addr = reinterpret_cast<uint64_t>(handler);
    g_idt[num].offsetLow  = addr & 0xFFFF;
    g_idt[num].selector   = 0x08;
    g_idt[num].ist        = 0;
    g_idt[num].typeAttr   = flags;
    g_idt[num].offsetMid  = (addr >> 16) & 0xFFFF;
    g_idt[num].offsetHigh = (addr >> 32) & 0xFFFFFFFF;
    g_idt[num].zero       = 0;
}

} // namespace

namespace BriansKernel {

void idt_init() {
    for (int i = 0; i < 256; ++i) {
        g_idt[i] = IDTEntry{};
    }

    void (*exceptions[32])() = {
        isr_0,  isr_1,  isr_2,  isr_3,  isr_4,  isr_5,  isr_6,  isr_7,
        isr_8,  isr_9,  isr_10, isr_11, isr_12, isr_13, isr_14, isr_15,
        isr_16, isr_17, isr_18, isr_19, isr_20, isr_21, isr_22, isr_23,
        isr_24, isr_25, isr_26, isr_27, isr_28, isr_29, isr_30, isr_31
    };

    for (uint8_t i = 0; i < 32; ++i) {
        idt_set_gate(i, exceptions[i], 0x8E);
    }

    idt_set_gate(32, irq_0, 0x8E);
    idt_set_gate(33, irq_1, 0x8E);
    idt_set_gate(44, irq_12, 0x8E);

    pic_remap();
    pit_init_100hz();

    g_idtr.limit = sizeof(g_idt) - 1;
    g_idtr.base  = reinterpret_cast<uint64_t>(&g_idt[0]);

    asm volatile("lidt %0" : : "m"(g_idtr));
    asm volatile("sti");
}

} // namespace BriansKernel

void print_hex64(uint64_t val) {
    const char* hex = "0123456789ABCDEF";
    BriansKernel::console_print("0x");
    for (int i = 60; i >= 0; i -= 4) {
        BriansKernel::console_putchar(hex[(val >> i) & 0xF]);
    }
}

extern "C" uint64_t interrupt_dispatch(BriansKernel::InterruptFrame* frame) {
    uint64_t nextRsp = reinterpret_cast<uint64_t>(frame);

    if (frame->intNo == 32) {
        BriansKernel::desktop_tick_timer();
        outb(0x20, 0x20);
        return scheduler_preempt_irq0(nextRsp);
    } else if (frame->intNo == 33) {
        BriansKernel::keyboard_handle_irq();
    } else if (frame->intNo == 44) {
        BriansKernel::mouse_handle_irq();
    } else if (frame->intNo < 32) {
        uint64_t cr2 = 0;
        asm volatile("mov %%cr2, %0" : "=r"(cr2));
        BriansKernel::console_print("\n[KERNEL PANIC] CPU Exception Vec=");
        print_hex64(frame->intNo);
        BriansKernel::console_print(" Err=");
        print_hex64(frame->errCode);
        BriansKernel::console_print("\n  RIP=");
        print_hex64(frame->rip);
        BriansKernel::console_print(" CR2=");
        print_hex64(cr2);
        BriansKernel::console_putchar('\n');
        while (true) {
            asm volatile("cli; hlt");
        }
    }

    if (frame->intNo >= 32 && frame->intNo < 48) {
        if (frame->intNo >= 40) {
            outb(0xA0, 0x20);
        }
        outb(0x20, 0x20);
    }
    return nextRsp;
}
