// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "ata.hpp"
#include "compositor.hpp"
#include "fat32.hpp"
#include "framebuffer.hpp"
#include "idt.hpp"
#include "keyboard.hpp"
#include "kutil.hpp"
#include "mouse.hpp"
#include "multiboot2.hpp"
#include "net.hpp"
#include "pmm.hpp"
#include "ramfs.hpp"
#include "scheduler.hpp"
#include "shell.hpp"
#include "terminal.hpp"
#include "usermode.hpp"
#include "vmm.hpp"

namespace {

using namespace BriansKernel;

// GRUB loads the system DLLs and programs next to the kernel; each module's
// command line is its path on drive C:.
void install_boot_modules(uint64_t info) {
    int count = 0;
    for (const MB2Tag* t = mb2_find_tag(info, MB2_TAG_MODULE); t; t = mb2_next_tag(info, t, MB2_TAG_MODULE)) {
        const auto* m = reinterpret_cast<const MB2ModuleTag*>(t);
        char path[VFS_MAX_PATH]; // GRUB escapes backslashes, so paths arrive with slashes
        str_copy(path, m->name, sizeof(path));
        for (char* c = path; *c; ++c) if (*c == '/') *c = '\\';
        if (ramfs_add_static(path, reinterpret_cast<const void*>(static_cast<uint64_t>(m->start)), m->end - m->start) == 0) ++count;
        else { serial_print("[BOOT] Could not install module "); serial_print(m->name); serial_print("\n"); }
    }
    serial_print(count ? "[BOOT] System files installed on C:.\n" : "[BOOT] No system files were supplied.\n");
}

} // namespace

extern "C" [[noreturn]] void kmain(uint64_t magic, uint64_t info) {
    serial_init();
    serial_print("\n[BOOT] BriansSoftwareWindows11 Pro x86_64 kernel starting...\n");
    if (magic != 0x36D76289) {
        serial_print("[BOOT] Not started by a Multiboot2 loader. Halted.\n");
        for (;;) asm volatile("cli; hlt");
    }

    vmm_init();
    pmm_init(info);
    usermode_init();
    idt_init(); // interrupts stay disabled until everything below is ready
    ramfs_init();
    install_boot_modules(info);

    console_clear();
    FramebufferInfo fb = fb_init_from_multiboot2(info);
    serial_print(fb.available ? "[GFX]  Framebuffer ready.\n" : "[GFX]  No usable framebuffer; serial console only.\n");
    if (net_init()) serial_print("[NET]  Intel E1000 ready.\n");
    if (ata_init() && fat32_mount() == Fat32State::Mounted) serial_print("[DISK] FAT32 volume mounted as D:.\n");
    keyboard_init();
    mouse_init();
    compositor_init(fb);

    scheduler_init();
    scheduler_spawn_kernel("desktop", desktop_task);
    scheduler_spawn_kernel("shell", shell_task);
    serial_print("[INIT] Desktop and shell started.\n");

    for (;;) asm volatile("sti; hlt"); // this context is now the idle task
}
