#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Brian Croner / Brians Software

set -euo pipefail

BUILD_DIR="build/kernel"
ISO_ROOT="${BUILD_DIR}/isodir"
KERNEL_ELF="${BUILD_DIR}/brians_kernel.elf"
ISO_FILE="build/BriansSoftwareWindows11.iso"
DISK_IMG="build/disk.img"

mkdir -p "${ISO_ROOT}/boot/grub"

if [[ ! -f "${DISK_IMG}" ]]; then
    dd if=/dev/zero of="${DISK_IMG}" bs=1M count=16 status=none
fi

echo "[1/3] Compiling bare-metal x86_64 kernel..."
CXXFLAGS="-std=c++20 -ffreestanding -O2 -Wall -Wextra -fno-exceptions -fno-rtti -mno-red-zone -Ikernel/include"

ASM_SRCS=(
    kernel/src/boot.S
    kernel/src/interrupts.S
    kernel/src/context_switch.S
    kernel/src/usermode.S
)
CPP_SRCS=(
    kernel/src/kernel.cpp
    kernel/src/idt.cpp
    kernel/src/keyboard.cpp
    kernel/src/mouse.cpp
    kernel/src/pmm.cpp
    kernel/src/vmm.cpp
    kernel/src/ramfs.cpp
    kernel/src/pe_exec.cpp
    kernel/src/scheduler.cpp
    kernel/src/usermode.cpp
    kernel/src/ata.cpp
    kernel/src/fat32.cpp
    kernel/src/net.cpp
    kernel/src/compositor.cpp
    kernel/src/framebuffer.cpp
    kernel/src/font8x16.cpp
    kernel/src/runtime.cpp
)

OBJS=()

if command -v x86_64-elf-g++ >/dev/null 2>&1; then
    for s in "${ASM_SRCS[@]}"; do
        obj="${BUILD_DIR}/$(basename "${s%.S}")_asm.o"
        x86_64-elf-as "${s}" -o "${obj}"
        OBJS+=("${obj}")
    done
    for c in "${CPP_SRCS[@]}"; do
        obj="${BUILD_DIR}/$(basename "${c%.cpp}").o"
        x86_64-elf-g++ -c "${c}" -o "${obj}" ${CXXFLAGS}
        OBJS+=("${obj}")
    done
    x86_64-elf-ld -n -T kernel/linker.ld -o "${KERNEL_ELF}" "${OBJS[@]}"
else
    for s in "${ASM_SRCS[@]}"; do
        obj="${BUILD_DIR}/$(basename "${s%.S}")_asm.o"
        clang --target=x86_64-none-elf -c "${s}" -o "${obj}"
        OBJS+=("${obj}")
    done
    for c in "${CPP_SRCS[@]}"; do
        obj="${BUILD_DIR}/$(basename "${c%.cpp}").o"
        clang++ --target=x86_64-none-elf -c "${c}" -o "${obj}" ${CXXFLAGS}
        OBJS+=("${obj}")
    done
    ld.lld -n -T kernel/linker.ld -o "${KERNEL_ELF}" "${OBJS[@]}"
fi

cp "${KERNEL_ELF}" "${ISO_ROOT}/boot/brians_kernel.elf"

cat << 'GRUBCFG' > "${ISO_ROOT}/boot/grub/grub.cfg"
insmod all_video
insmod efi_gop
insmod gfxterm
set timeout=0
set default=0
set gfxmode=1280x720x32,auto
set gfxpayload=keep

menuentry "BriansSoftwareWindows11 Pro (AGPLv3)" {
    multiboot2 /boot/brians_kernel.elf
    boot
}
GRUBCFG

LLD_LINK_BIN="$(command -v lld-link || true)"
if [[ -z "${LLD_LINK_BIN}" && -x "/opt/homebrew/opt/llvm/bin/lld-link" ]]; then
    LLD_LINK_BIN="/opt/homebrew/opt/llvm/bin/lld-link"
elif [[ -z "${LLD_LINK_BIN}" && -x "/usr/local/opt/llvm/bin/lld-link" ]]; then
    LLD_LINK_BIN="/usr/local/opt/llvm/bin/lld-link"
fi

if command -v clang++ >/dev/null 2>&1 && [[ -n "${LLD_LINK_BIN}" ]]; then
    echo "[1.5/3] Cross-compiling standalone Win32 PE32+ SYSINFO.EXE..."
    clang++ --target=x86_64-pc-windows-msvc -O2 -ffreestanding -fno-exceptions -fno-rtti -mno-stack-arg-probe -mno-sse -mno-sse2 -c user_apps/sysinfo_app.cpp -o build/sysinfo_app.obj
    "${LLD_LINK_BIN}" /DLL /NOENTRY /MACHINE:X64 /DEF:user_apps/kernel32_stub.def /OUT:build/kernel32_stub.dll
    "${LLD_LINK_BIN}" /SUBSYSTEM:CONSOLE /ENTRY:mainCRTStartup /NODEFAULTLIB /FIXED /BASE:0x140000000 /OUT:build/SYSINFO.EXE build/sysinfo_app.obj build/kernel32_stub.lib
    python3 tools/inject_fat32.py "${DISK_IMG}" build/SYSINFO.EXE SYSINFO.EXE
    clang++ --target=x86_64-pc-windows-msvc -O2 -ffreestanding -fno-exceptions -fno-rtti -mno-stack-arg-probe -mno-sse -mno-sse2 -c user_apps/netfetch_app.cpp -o build/netfetch_app.obj
    "${LLD_LINK_BIN}" /SUBSYSTEM:CONSOLE /ENTRY:mainCRTStartup /NODEFAULTLIB /FIXED /BASE:0x140000000 /OUT:build/NETFETCH.EXE build/netfetch_app.obj build/kernel32_stub.lib
    python3 tools/inject_fat32.py "${DISK_IMG}" build/NETFETCH.EXE NETFETCH.EXE
    clang++ --target=x86_64-pc-windows-msvc -O2 -ffreestanding -fno-exceptions -fno-rtti -mno-stack-arg-probe -mno-sse -mno-sse2 -c user_apps/worker_app.cpp -o build/worker_app.obj
    "${LLD_LINK_BIN}" /SUBSYSTEM:CONSOLE /ENTRY:mainCRTStartup /NODEFAULTLIB /FIXED /BASE:0x140000000 /OUT:build/WORKER.EXE build/worker_app.obj build/kernel32_stub.lib
    python3 tools/inject_fat32.py "${DISK_IMG}" build/WORKER.EXE WORKER.EXE
    clang++ --target=x86_64-pc-windows-msvc -O2 -ffreestanding -fno-exceptions -fno-rtti -mno-stack-arg-probe -mno-sse -mno-sse2 -c user_apps/gui_app.cpp -o build/gui_app.obj
    "${LLD_LINK_BIN}" /SUBSYSTEM:CONSOLE /ENTRY:mainCRTStartup /NODEFAULTLIB /FIXED /BASE:0x140000000 /OUT:build/GUIAPP.EXE build/gui_app.obj build/kernel32_stub.lib
    python3 tools/inject_fat32.py "${DISK_IMG}" build/GUIAPP.EXE GUIAPP.EXE
fi

echo "[2/3] Generating bootable ISO image..." 
GRUB_MKRESCUE=""
if command -v grub-mkrescue >/dev/null 2>&1; then
    GRUB_MKRESCUE="grub-mkrescue"
elif command -v x86_64-elf-grub-mkrescue >/dev/null 2>&1; then
    GRUB_MKRESCUE="x86_64-elf-grub-mkrescue"
else
    echo "[ERROR] grub-mkrescue not found."
    exit 1
fi

"${GRUB_MKRESCUE}" -o "${ISO_FILE}" "${ISO_ROOT}"

if [[ "${1:-}" == "--no-run" ]]; then
    echo "[3/3] --no-run specified; ISO built at ${ISO_FILE}."
    exit 0
fi

QEMU_FW_ARGS=()
OVMF_LOCAL="build/edk2-x86_64-code.fd"
QEMU_BIN="$(command -v qemu-system-x86_64 || true)"
QEMU_SHARE=""
if [[ -n "${QEMU_BIN}" ]]; then
    QEMU_REAL="$(python3 -c "import os,sys; print(os.path.realpath(sys.argv[1]))" "${QEMU_BIN}")"
    QEMU_SHARE="$(dirname "${QEMU_REAL}")/../share/qemu"
fi

if [[ ! -f "${OVMF_LOCAL}" ]]; then
    for cand in \
        "${QEMU_SHARE}/edk2-x86_64-code.fd" \
        "/opt/homebrew/share/qemu/edk2-x86_64-code.fd" \
        "/usr/local/share/qemu/edk2-x86_64-code.fd" \
        "/usr/share/OVMF/OVMF_CODE.fd"; do
        if [[ -f "${cand}" ]]; then
            cp "${cand}" "${OVMF_LOCAL}"
            break
        fi
    done
fi

if [[ ! -f "${OVMF_LOCAL}" ]]; then
    for bz in \
        "${QEMU_SHARE}/edk2-x86_64-code.fd.bz2" \
        "/opt/homebrew/share/qemu/edk2-x86_64-code.fd.bz2" \
        "/usr/local/share/qemu/edk2-x86_64-code.fd.bz2"; do
        if [[ -f "${bz}" ]]; then
            bunzip2 -c "${bz}" > "${OVMF_LOCAL}"
            break
        fi
    done
fi

if [[ -f "${OVMF_LOCAL}" ]]; then
    QEMU_FW_ARGS=(-drive "if=pflash,format=raw,readonly=on,file=${OVMF_LOCAL}")
fi

echo "[3/3] Booting ${ISO_FILE} + ${DISK_IMG} in QEMU..."
qemu-system-x86_64 \
    ${QEMU_FW_ARGS[@]+"${QEMU_FW_ARGS[@]}"} \
    -cdrom "${ISO_FILE}" \
    -drive file="${DISK_IMG}",format=raw,index=0,media=disk \
    -netdev user,id=net0 -device e1000,netdev=net0 \
    -m 512M \
    -serial stdio \
    -no-reboot
