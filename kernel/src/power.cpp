// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "power.hpp"
#include "ata.hpp"
#include "compositor.hpp"
#include "idt.hpp"
#include "kutil.hpp"
#include "terminal.hpp"

namespace BriansKernel {

void system_reboot() {
    ata_flush();
    asm volatile("cli");
    outb(0xCF9, 0x02); // PCI reset control
    outb(0xCF9, 0x06);
    for (int i = 0; i < 100000 && (inb(0x64) & 0x02); ++i) {}
    outb(0x64, 0xFE); // keyboard controller reset line
    IDTPointer none{ 0, 0 };
    asm volatile("lidt %0; int3" : : "m"(none)); // last resort: triple fault
    for (;;) asm volatile("hlt");
}

void system_shutdown() {
    ata_flush();
    outw(0x604, 0x2000);  // QEMU
    outw(0xB004, 0x2000); // Bochs and old QEMU
    outw(0x4004, 0x3400); // VirtualBox
    // Real machines need an ACPI interpreter to power off, which this kernel does not have.
    console_print("\nIt is now safe to turn off your computer.\n");
    compositor_flush_now();
    for (;;) asm volatile("cli; hlt");
}

} // namespace BriansKernel
