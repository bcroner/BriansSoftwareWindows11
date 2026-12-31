# BriansSoftwareWindows11

An open-source, clean-room operating system and Win32-compatible desktop environment built from scratch in C++20 and x86_64 assembly, licensed under **GNU AGPL-3.0-or-later**.

It boots on BIOS and UEFI machines, runs each program in its own protected address space, and loads real 64-bit Windows programs: C and C++ console programs built with stock MinGW-w64 run unmodified.

![The desktop, with the terminal, Notepad, Calculator and System Monitor](docs/desktop.png)

## Building & Running in QEMU

```bash
git submodule update --init
./tools/build_iso_and_run.sh            # build everything and start QEMU
./tools/build_iso_and_run.sh --no-run   # build only
python3 tests/qemu_smoke_test.py        # boot it and test it automatically
```

| | Packages |
|---|---|
| macOS | `brew install llvm lld x86_64-elf-grub xorriso mtools qemu` |
| Ubuntu | `apt install clang lld grub-pc-bin grub-efi-amd64-bin grub-common xorriso mtools qemu-system-x86 ovmf` |

The build produces `build/BriansSoftwareWindows11.iso` and `build/disk.img`. The disk image is created once and keeps your files between builds. To put your own program on it:

```bash
x86_64-w64-mingw32-gcc hello.c -o HELLO2.EXE
python3 tools/fat32_image.py put build/disk.img HELLO2.EXE   # then type: D:\HELLO2
```

## Using It

Drive `C:` is a RAM disk and starts fresh at every boot. Drive `D:` is the FAT32 disk, so save there. Type `help` in the terminal for the commands. The terminal is also available on the serial port.

`Up`/`Down` recall commands, `PgUp`/`PgDn` scroll, `Ctrl+C` stops a program, `Alt+Tab` switches windows and `Alt+F4` closes one. Clicking `X` twice on a window that no longer responds ends its program.

**Nothing is ever formatted automatically.** A disk that holds something other than FAT32 is left untouched; only `format D: /yes` writes a new file system, and it erases the first ATA disk.

## Bare-Metal Kernel (`kernel/`)

* **Boot (`boot.S`, `linker.ld`)**: Multiboot2, long mode, SSE, a supervisor-only 4 GiB identity map and a `1280x720x32` framebuffer.
* **Memory (`pmm.cpp`, `vmm.cpp`)**: page-frame allocator for the first 4 GiB of RAM, a growing kernel heap that merges and returns free memory, and a private 4-level address space per process with no-execute and read-only pages.
* **Processes (`scheduler.cpp`, `process.cpp`, `usermode.*`, `syscall.cpp`)**: 100 Hz preemptive scheduling of Ring-3 programs, one kernel stack per task, SSE state switching, `SYSCALL`/`SYSRET` with checked pointers. A crashing program is reported and ended; the system carries on.
* **PE32+ Loader (`pe_exec.cpp`)**: sections with their own protection, relocations, imports by name and ordinal, and DLL dependencies.
* **Storage (`ata.cpp`, `fat32.cpp`, `ramfs.cpp`, `vfs.cpp`)**: LBA28 ATA PIO, FAT32 with folders of any size and long-name reading, and a RAM disk behind one path layer.
* **Networking (`net.cpp`)**: Intel E1000 (82540EM, 82545EM), ARP, DHCP, ICMP, DNS, TCP with retransmission, and HTTP.
* **Desktop (`compositor.cpp`, `terminal.cpp`, `keyboard.cpp`, `mouse.cpp`)**: double-buffered windows, taskbar, Start menu, File Explorer and terminal.

## Win32 System DLLs (`system_dlls/`)

`kernel32`, `user32`, `gdi32` and `msvcrt` are real DLLs that run in Ring-3 and are written from public API documentation. Each `.def` file lists what that DLL provides; a program that needs anything else is refused with the name of the missing function.

`user_apps/` holds the bundled programs. Notepad, Calculator, System Monitor and Hello are ordinary Win32 sources that also compile for real Windows.

Not there yet: threads (`CreateThread`), C++ exceptions and structured exception handling, child windows and common controls, most Unicode (`...W`) functions, TLS/HTTPS, USB, sound, and power-off on real hardware.

## Hosted Development Tools (macOS and Linux)

```bash
cmake -B build/hosted && cmake --build build/hosted -j4
ctest --test-dir build/hosted --output-on-failure
./build/hosted/shell/brians_shell                       # desktop shell in a window
./build/hosted/win32-layer/pe_inspect program.exe       # list sections and imports
```

* **`win32-layer/`**: a headless Win32 API over POSIX, a PE32+ parser, and a bridge to the shared [BriansSoftwareNet](https://github.com/bcroner/BriansSoftwareNet) stack.
* **`shell/`**: a Dear ImGui desktop with Explorer, terminal, Notepad and edge snapping. SDL2 and Dear ImGui are downloaded when they are not installed.

## License

Copyright (C) 2026 Brian Croner / Brians Software.

Licensed under the **GNU Affero General Public License v3.0 or later** (`AGPL-3.0-or-later`). See [LICENSE](LICENSE) for full terms.

Windows is a trademark of Microsoft Corporation. This project is not affiliated with or endorsed by Microsoft.
