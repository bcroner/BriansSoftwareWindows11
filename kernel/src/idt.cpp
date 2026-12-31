// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "idt.hpp"
#include "compositor.hpp"
#include "keyboard.hpp"
#include "kutil.hpp"
#include "mouse.hpp"
#include "process.hpp"
#include "scheduler.hpp"
#include "terminal.hpp"
#include "usermode.hpp"

extern "C" const uint64_t isr_table[49];

namespace {

using namespace BriansKernel;

alignas(16) IDTEntry g_idt[256];

void io_wait() { outb(0x80, 0); }

void pic_remap() {
    outb(0x20, 0x11); io_wait();
    outb(0xA0, 0x11); io_wait();
    outb(0x21, 0x20); io_wait();
    outb(0xA1, 0x28); io_wait();
    outb(0x21, 0x04); io_wait();
    outb(0xA1, 0x02); io_wait();
    outb(0x21, 0x01); io_wait();
    outb(0xA1, 0x01); io_wait();
    outb(0x21, 0xF8); // IRQ0 timer, IRQ1 keyboard, IRQ2 cascade
    outb(0xA1, 0xEF); // IRQ12 mouse
}

bool irq_is_spurious(uint64_t vec) {
    // A line that dropped before it was acknowledged shows up as IRQ 7 or 15
    // with its in-service bit clear.
    if (vec != 39 && vec != 47) return false;
    uint16_t port = vec == 39 ? 0x20 : 0xA0;
    outb(port, 0x0B);
    if (inb(port) & 0x80) return false;
    if (vec == 47) outb(0x20, 0x20);
    return true;
}

void print_hex(const char* label, uint64_t v) {
    char b[20] = "0x0000000000000000";
    for (int i = 0; i < 16; ++i) b[2 + i] = "0123456789ABCDEF"[(v >> (60 - i * 4)) & 0xF];
    console_print(label);
    console_print(b);
}

[[noreturn]] void kernel_panic(const InterruptFrame* f, uint64_t cr2) {
    console_print("\n[KERNEL PANIC] CPU exception");
    print_hex(" vector=", f->intNo);
    print_hex(" error=", f->errCode);
    print_hex("\n  RIP=", f->rip);
    print_hex(" CR2=", cr2);
    print_hex("\n  RSP=", f->rsp);
    console_print("\nThe system has been halted.\n");
    compositor_flush_now();
    for (;;) asm volatile("cli; hlt");
}

// A fault in Ring-3 ends that program and nothing else.
void user_fault(const InterruptFrame* f, uint64_t cr2) {
    uint32_t code = 0xC0000005; // STATUS_ACCESS_VIOLATION
    const char* what = "access violation";
    switch (f->intNo) {
        case 0:  code = 0xC0000094; what = "integer divide by zero"; break;
        case 1:  code = 0x80000004; what = "single step"; break;
        case 3:  code = 0x80000003; what = "breakpoint"; break;
        case 6:  code = 0xC000001D; what = "illegal instruction"; break;
        case 16:
        case 19: code = 0xC000008E; what = "floating point error"; break;
        default: break;
    }
    TaskInfo info{};
    for (size_t i = 0; scheduler_task_info(i, info); ++i) {
        if (info.pid == task_current_pid()) break;
    }
    console_print("\n[");
    console_print(info.name);
    console_print("] stopped: ");
    console_print(what);
    print_hex(" at ", f->rip);
    if (f->intNo == 14) print_hex(", address ", cr2);
    console_print("\n");
    task_exit(code);
}

} // namespace

namespace BriansKernel {

void idt_init() {
    for (int i = 0; i < 49; ++i) {
        uint64_t a = isr_table[i];
        g_idt[i].offsetLow  = static_cast<uint16_t>(a);
        g_idt[i].selector   = KERNEL_CS;
        g_idt[i].ist        = i == 8 ? 1 : 0;
        g_idt[i].typeAttr   = i == 3 ? 0xEE : 0x8E; // INT3 is legal from Ring-3
        g_idt[i].offsetMid  = static_cast<uint16_t>(a >> 16);
        g_idt[i].offsetHigh = static_cast<uint32_t>(a >> 32);
    }
    pic_remap();

    uint16_t divisor = static_cast<uint16_t>(1193182 / TIMER_HZ);
    outb(0x43, 0x36);
    outb(0x40, static_cast<uint8_t>(divisor));
    outb(0x40, static_cast<uint8_t>(divisor >> 8));

    IDTPointer idtr{ sizeof(g_idt) - 1, reinterpret_cast<uint64_t>(g_idt) };
    asm volatile("lidt %0" : : "m"(idtr));
}

} // namespace BriansKernel

extern "C" uint64_t interrupt_dispatch(BriansKernel::InterruptFrame* frame) {
    using namespace BriansKernel;
    uint64_t rsp = reinterpret_cast<uint64_t>(frame);
    bool fromUser = (frame->cs & 3) == 3;

    if (frame->intNo < 32) {
        uint64_t cr2;
        asm volatile("mov %%cr2, %0" : "=r"(cr2));
        if (!fromUser) kernel_panic(frame, cr2);
        if (frame->intNo == 14 && !(frame->errCode & 1) && process_grow_stack(task_current_process(), cr2)) return rsp;
        asm volatile("sti");
        user_fault(frame, cr2);
        return rsp;
    }

    if (frame->intNo == 48) return scheduler_switch(rsp);
    if (irq_is_spurious(frame->intNo)) return rsp;

    if (frame->intNo == 32) scheduler_tick();
    else if (frame->intNo == 33) keyboard_handle_irq();
    else if (frame->intNo == 44) mouse_handle_irq();

    if (frame->intNo >= 40) outb(0xA0, 0x20);
    outb(0x20, 0x20);

    if (fromUser) task_check_abort();
    if (fromUser || scheduler_current_is_idle()) return scheduler_switch(rsp);
    return rsp;
}
