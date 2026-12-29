# BriansSoftwareWindows11

An open-source, clean-room operating system and Win32-compatible desktop environment built from scratch in C++20 and x86_64 assembly, licensed under **GNU AGPL-3.0-or-later**.

## Bare-Metal Kernel Subsystems (`kernel/`)
* **Boot & Long Mode (`boot.S`, `linker.ld`)**: Multiboot2 header requesting a `1280x720x32bpp` linear framebuffer, 64-bit GDT, and 4 GiB identity-mapped 2 MiB huge-page tables.
* **Memory Management (`pmm.cpp`, `vmm.cpp`)**: Physical page-frame bitmap allocator (`4 KiB` frames), `kmalloc`/`kfree` kernel heap, and per-process 4-level `CR3` (`PML4 -> PDPT -> PD -> PT`) virtual address space isolation.
* **Ring-3 User Mode & PE32+ Loader (`usermode.S`, `usermode.cpp`, `pe_exec.cpp`)**: 64-bit TSS, `SYSCALL`/`SYSRET` MSR setup, and Windows x86_64 Portable Executable (`.exe`) loader executing binaries at `VA 0x0000000140000000` in CPL=3 with IAT symbol resolution (`WriteConsoleText`, `ExitProcess`).
* **Interrupts, Timer & Multitasking (`idt.cpp`, `interrupts.S`, `scheduler.cpp`, `context_switch.S`)**: 64-bit IDT, 8259 PIC remapping, 100 Hz PIT system timer (`IRQ0`), and round-robin kernel task scheduler.
* **Storage & Filesystems (`ramfs.cpp`, `ata.cpp`, `fat32.cpp`)**: In-memory virtual filesystem (`C:\`), 28-bit LBA ATA PIO primary master disk driver, and multi-cluster FAT32 filesystem (`fat32dir`, `fat32save`, `fat32read`, `fat32run`).
* **Networking (`net.cpp`)**: PCI bus enumerator, Intel 82540EM (`E1000`) Gigabit Ethernet DMA driver, ARP resolution, and IPv4/ICMP Echo (`netinfo`, `ping`).
* **Multi-Window Compositor & HID (`framebuffer.cpp`, `font8x16.cpp`, `compositor.cpp`, `keyboard.cpp`, `mouse.cpp`)**: Clean-room `8x16` bitmap font renderer, PS/2 keyboard (`IRQ1`) & mouse (`IRQ12`) drivers, draggable/minimizable Terminal & File Explorer windows, and centered taskbar.

## Building & Running in QEMU
```bash
# Build bootable x86_64 ISO + 16 MiB FAT32 disk image and launch QEMU with E1000 networking
./tools/build_iso_and_run.sh
```

## License
Copyright (C) 2026 Brian Croner / Brians Software.

Licensed under the **GNU Affero General Public License v3.0 or later** (`AGPL-3.0-or-later`). See [LICENSE](https://gnu.org) for full terms.
