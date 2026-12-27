# BriansSoftwareWindows11

An open-source, clean-room operating system and Win32-compatible desktop environment built from scratch and licensed under **GNU AGPL-3.0-or-later**.

## Architecture Overview

```mermaid
graph TD
    A[Win32 / Native Applications] --> B[Win32 Compatibility Layer]
    A --> C[Desktop Shell & Compositor]
    B --> D[System Call & Object Manager]
    C --> D
    D --> E[Microkernel / Hybrid Core & HAL]
    E --> F[Hardware / QEMU Virtual Machine]
```

* **`kernel/`**: Core scheduler, virtual memory manager, IPC, and Hardware Abstraction Layer (HAL).
* **`win32-layer/`**: Clean-room implementations of core Windows APIs (`kernel32`, `user32`, `gdi32`).
* **`shell/`**: Windows 11-inspired desktop shell featuring a centered taskbar, Start menu, window snapping, and file explorer.
* **`tools/`**: Bootable ISO generator (`grub-mkrescue`) and QEMU test scripts.

## Clean-Room Policy
All code in this repository is written strictly from public specifications and observable behavior. No proprietary source code is referenced or permitted.

## Building & Testing

### Prerequisites
* `cmake` (>= 3.20)
* `clang` / `gcc` (C++20 support)
* `xorriso`, `grub-pc-bin` / `grub-efi`, and `qemu-system-x86_64` (for ISO boot testing)

### Compile Workspace
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j\$(nproc 2>/dev/null || sysctl -n hw.ncpu)
```

## License
Copyright (C) 2026 Brian Croner / Brians Software.  
Licensed under the **GNU Affero General Public License v3.0 or later**. See [LICENSE](LICENSE) for full terms.
