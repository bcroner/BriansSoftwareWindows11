#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Brian Croner / Brians Software

set -euo pipefail

BUILD_DIR="build/kernel"
ISO_ROOT="${BUILD_DIR}/isodir"
KERNEL_ELF="${BUILD_DIR}/brians_kernel.elf"
ISO_FILE="build/BriansSoftwareWindows11.iso"

mkdir -p "${ISO_ROOT}/boot/grub"

echo "[1/3] Compiling bare-metal x86_64 kernel + PMM + Mouse + Framebuffer..."
CXXFLAGS="-std=c++20 -ffreestanding -O2 -Wall -Wextra -fno-exceptions -fno-rtti -mno-red-zone -Ikernel/include"

if command -v x86_64-elf-g++ >/dev/null 2>&1; then
    x86_64-elf-as kernel/src/boot.S -o "${BUILD_DIR}/boot.o"
    x86_64-elf-as kernel/src/interrupts.S -o "${BUILD_DIR}/interrupts.o"
    x86_64-elf-g++ -c kernel/src/kernel.cpp -o "${BUILD_DIR}/kernel.o" ${CXXFLAGS}
    x86_64-elf-g++ -c kernel/src/idt.cpp -o "${BUILD_DIR}/idt.o" ${CXXFLAGS}
    x86_64-elf-g++ -c kernel/src/keyboard.cpp -o "${BUILD_DIR}/keyboard.o" ${CXXFLAGS}
    x86_64-elf-g++ -c kernel/src/mouse.cpp -o "${BUILD_DIR}/mouse.o" ${CXXFLAGS}
    x86_64-elf-g++ -c kernel/src/pmm.cpp -o "${BUILD_DIR}/pmm.o" ${CXXFLAGS}
    x86_64-elf-g++ -c kernel/src/framebuffer.cpp -o "${BUILD_DIR}/framebuffer.o" ${CXXFLAGS}
    x86_64-elf-g++ -c kernel/src/font8x16.cpp -o "${BUILD_DIR}/font8x16.o" ${CXXFLAGS}
    x86_64-elf-ld -n -T kernel/linker.ld -o "${KERNEL_ELF}" \
        "${BUILD_DIR}/boot.o" "${BUILD_DIR}/interrupts.o" \
        "${BUILD_DIR}/kernel.o" "${BUILD_DIR}/idt.o" \
        "${BUILD_DIR}/keyboard.o" "${BUILD_DIR}/mouse.o" "${BUILD_DIR}/pmm.o" \
        "${BUILD_DIR}/framebuffer.o" "${BUILD_DIR}/font8x16.o"
else
    clang --target=x86_64-none-elf -c kernel/src/boot.S -o "${BUILD_DIR}/boot.o"
    clang --target=x86_64-none-elf -c kernel/src/interrupts.S -o "${BUILD_DIR}/interrupts.o"
    clang++ --target=x86_64-none-elf -c kernel/src/kernel.cpp -o "${BUILD_DIR}/kernel.o" ${CXXFLAGS}
    clang++ --target=x86_64-none-elf -c kernel/src/idt.cpp -o "${BUILD_DIR}/idt.o" ${CXXFLAGS}
    clang++ --target=x86_64-none-elf -c kernel/src/keyboard.cpp -o "${BUILD_DIR}/keyboard.o" ${CXXFLAGS}
    clang++ --target=x86_64-none-elf -c kernel/src/mouse.cpp -o "${BUILD_DIR}/mouse.o" ${CXXFLAGS}
    clang++ --target=x86_64-none-elf -c kernel/src/pmm.cpp -o "${BUILD_DIR}/pmm.o" ${CXXFLAGS}
    clang++ --target=x86_64-none-elf -c kernel/src/framebuffer.cpp -o "${BUILD_DIR}/framebuffer.o" ${CXXFLAGS}
    clang++ --target=x86_64-none-elf -c kernel/src/font8x16.cpp -o "${BUILD_DIR}/font8x16.o" ${CXXFLAGS}
    ld.lld -n -T kernel/linker.ld -o "${KERNEL_ELF}" \
        "${BUILD_DIR}/boot.o" "${BUILD_DIR}/interrupts.o" \
        "${BUILD_DIR}/kernel.o" "${BUILD_DIR}/idt.o" \
        "${BUILD_DIR}/keyboard.o" "${BUILD_DIR}/mouse.o" "${BUILD_DIR}/pmm.o" \
        "${BUILD_DIR}/framebuffer.o" "${BUILD_DIR}/font8x16.o"
fi

cp "${KERNEL_ELF}" "${ISO_ROOT}/boot/brians_kernel.elf"

cat << 'GRUBCFG' > "${ISO_ROOT}/boot/grub/grub.cfg"
set timeout=0
set default=0
set gfxmode=1280x720x32
set gfxpayload=keep

menuentry "BriansSoftwareWindows11 Pro (AGPLv3)" {
    multiboot2 /boot/brians_kernel.elf
    boot
}
GRUBCFG

echo "[2/3] Generating bootable ISO image..."
if command -v grub-mkrescue >/dev/null 2>&1; then
    grub-mkrescue -o "${ISO_FILE}" "${ISO_ROOT}"
elif command -v x86_64-elf-grub-mkrescue >/dev/null 2>&1; then
    x86_64-elf-grub-mkrescue -o "${ISO_FILE}" "${ISO_ROOT}"
else
    echo "[ERROR] grub-mkrescue not found."
    exit 1
fi

if [[ "${1:-}" == "--no-run" ]]; then
    echo "[3/3] --no-run specified; ISO built at ${ISO_FILE}."
    exit 0
fi

echo "[3/3] Booting ${ISO_FILE} in QEMU..."
qemu-system-x86_64 \
    -cdrom "${ISO_FILE}" \
    -m 512M \
    -serial stdio \
    -no-reboot
