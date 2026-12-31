#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Brian Croner / Brians Software
#
# Builds the kernel, the Win32 system DLLs, the bundled programs, a bootable ISO
# and a FAT32 disk image, then starts QEMU. With --no-run it stops after building.
#
#   macOS:  brew install llvm lld x86_64-elf-grub xorriso mtools qemu
#   Ubuntu: apt install clang lld grub-pc-bin grub-efi-amd64-bin grub-common \
#                       xorriso mtools qemu-system-x86 ovmf

set -euo pipefail
cd "$(dirname "$0")/.."

OUT="build/kernel"
WIN="build/win32"
ISO_ROOT="${OUT}/isodir"
SYS_DIR="${ISO_ROOT}/boot/system"
ISO_FILE="build/BriansSoftwareWindows11.iso"
DISK_IMG="build/disk.img"

rm -rf "${ISO_ROOT}"
mkdir -p "${OUT}" "${WIN}" "${SYS_DIR}" "${ISO_ROOT}/boot/grub"

die() { echo "[ERROR] $*" >&2; exit 1; }

# Finds a tool on PATH or in a Homebrew keg.
find_tool() {
    local name dir
    for name in "$@"; do
        if command -v "${name}" >/dev/null 2>&1; then command -v "${name}"; return 0; fi
        for dir in /opt/homebrew/opt/llvm/bin /opt/homebrew/opt/lld/bin /usr/local/opt/llvm/bin /usr/local/opt/lld/bin; do
            if [[ -x "${dir}/${name}" ]]; then echo "${dir}/${name}"; return 0; fi
        done
    done
    return 1
}

CLANGXX="$(find_tool clang++)" || die "clang++ is required."
LLD_LINK="$(find_tool lld-link)" || die "lld-link is required to build the Windows DLLs and programs (install lld)."
GRUB_MKRESCUE="$(find_tool grub-mkrescue x86_64-elf-grub-mkrescue i686-elf-grub-mkrescue grub2-mkrescue)" || die "grub-mkrescue is required."

echo "[1/4] Compiling the x86_64 kernel..."
# The kernel must never touch SSE or x87 registers: they belong to programs.
CXXFLAGS=(-std=c++20 -ffreestanding -O2 -Wall -Wextra -fno-exceptions -fno-rtti -fno-threadsafe-statics
          -fno-stack-protector -fno-builtin -fno-pic -mno-red-zone -mgeneral-regs-only -Ikernel/include)
if command -v x86_64-elf-g++ >/dev/null 2>&1; then
    CXX=(x86_64-elf-g++); AS=(x86_64-elf-as); LD=(x86_64-elf-ld)
else
    CXX=("${CLANGXX}" --target=x86_64-none-elf)
    AS=("${CLANGXX}" --target=x86_64-none-elf -c)
    LD=("$(find_tool ld.lld)") || die "ld.lld is required."
fi
OBJS=()
for src in kernel/src/*.S; do
    obj="${OUT}/$(basename "${src%.S}")_asm.o"
    "${AS[@]}" "${src}" -o "${obj}"
    OBJS+=("${obj}")
done
for src in kernel/src/*.cpp; do
    obj="${OUT}/$(basename "${src%.cpp}").o"
    "${CXX[@]}" "${CXXFLAGS[@]}" -c "${src}" -o "${obj}"
    OBJS+=("${obj}")
done
"${LD[@]}" -n -T kernel/linker.ld -o "${ISO_ROOT}/boot/brians_kernel.elf" "${OBJS[@]}"

echo "[2/4] Building the Win32 system DLLs and programs..."
WINFLAGS=(--target=x86_64-pc-windows-msvc -std=c++20 -O2 -ffreestanding -fno-builtin -fno-exceptions -fno-rtti
          -fno-threadsafe-statics -fno-stack-protector -mno-stack-arg-probe -Wall -Wextra
          -Isystem_dlls/include -Ikernel/include)
wincc() { "${CLANGXX}" "${WINFLAGS[@]}" "${@:3}" -c "$1" -o "$2"; }

for src in kernel32 user32 gdi32 msvcrt format crtmem; do
    wincc "system_dlls/${src}.cpp" "${WIN}/${src}.obj" -DBRIANS_BUILDING_DLL
done
dll() { # dll NAME BASE EXTRA_INPUTS...
    "${LLD_LINK}" /NOLOGO /DLL /NOENTRY /NODEFAULTLIB /MACHINE:X64 "/BASE:$2" "/DEF:system_dlls/$1.def" \
        "/IMPLIB:${WIN}/$1.lib" "/OUT:${SYS_DIR}/$1.dll" "${WIN}/$1.obj" "${WIN}/crtmem.obj" "${@:3}"
}
dll kernel32 0x180000000
dll gdi32    0x181000000 "${WIN}/kernel32.lib"
dll user32   0x182000000 "${WIN}/format.obj" "${WIN}/gdi32.lib" "${WIN}/kernel32.lib"
dll msvcrt   0x183000000 "${WIN}/format.obj" "${WIN}/kernel32.lib"

program() { # program SOURCE OUTPUT SUBSYSTEM
    local entry=mainCRTStartup
    [[ "$3" == WINDOWS ]] && entry=WinMainCRTStartup
    wincc "user_apps/$1.cpp" "${WIN}/$1.obj"
    "${LLD_LINK}" /NOLOGO "/SUBSYSTEM:$3" "/ENTRY:${entry}" /NODEFAULTLIB /BASE:0x140000000 "/OUT:$2" \
        "${WIN}/$1.obj" "${WIN}/crtmem.obj" "${WIN}/kernel32.lib" "${WIN}/user32.lib" "${WIN}/gdi32.lib"
}
program hello        "${SYS_DIR}/hello.exe"    CONSOLE
program sysinfo_app  "${SYS_DIR}/sysinfo.exe"  CONSOLE
program worker_app   "${SYS_DIR}/worker.exe"   CONSOLE
program netfetch_app "${SYS_DIR}/netfetch.exe" CONSOLE
program notepad      "${SYS_DIR}/notepad.exe"  WINDOWS
program calc         "${SYS_DIR}/calc.exe"     WINDOWS
program gui_app      "${SYS_DIR}/guiapp.exe"   WINDOWS

echo "[3/4] Generating the ISO and disk image..."
{
    cat <<'GRUBCFG'
insmod all_video
insmod gfxterm
set timeout=0
set default=0
set gfxmode=1280x720x32,1280x800x32,1024x768x32,auto
set gfxpayload=keep

menuentry "BriansSoftwareWindows11 Pro (AGPLv3)" {
    multiboot2 /boot/brians_kernel.elf
GRUBCFG
    for f in "${SYS_DIR}"/*; do
        echo "    module2 /boot/system/$(basename "${f}") Windows/System32/$(basename "${f}")"
    done
    echo "    boot"
    echo "}"
} > "${ISO_ROOT}/boot/grub/grub.cfg"
"${GRUB_MKRESCUE}" -o "${ISO_FILE}" "${ISO_ROOT}" >"${OUT}/mkrescue.log" 2>&1 || { cat "${OUT}/mkrescue.log" >&2; die "grub-mkrescue failed."; }

# The disk keeps your files between builds: it is created once, then only updated.
[[ -f "${DISK_IMG}" ]] || python3 tools/fat32_image.py create "${DISK_IMG}" 64
python3 tools/fat32_image.py put "${DISK_IMG}" "${SYS_DIR}/sysinfo.exe" "${SYS_DIR}/netfetch.exe" "${SYS_DIR}/worker.exe" "${SYS_DIR}/guiapp.exe"

if [[ "${1:-}" == "--no-run" ]]; then
    echo "[4/4] Built ${ISO_FILE} and ${DISK_IMG}."
    exit 0
fi

QEMU="$(find_tool qemu-system-x86_64)" || die "qemu-system-x86_64 is required to run the system."
QEMU_ARGS=()
# Use UEFI firmware only when GRUB put an EFI loader on the ISO; otherwise BIOS.
if LC_ALL=C grep -aq 'EFI\.IMG' "${ISO_FILE}"; then
    QEMU_SHARE="$(python3 -c 'import os,sys; print(os.path.join(os.path.dirname(os.path.realpath(sys.argv[1])), "..", "share", "qemu"))' "${QEMU}")"
    OVMF="build/edk2-x86_64-code.fd"
    if [[ ! -f "${OVMF}" ]]; then
        for cand in "${QEMU_SHARE}/edk2-x86_64-code.fd" /opt/homebrew/share/qemu/edk2-x86_64-code.fd \
                    /usr/local/share/qemu/edk2-x86_64-code.fd /usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/OVMF/OVMF_CODE.fd; do
            if [[ -f "${cand}" ]]; then cp "${cand}" "${OVMF}"; break; fi
            if [[ -f "${cand}.bz2" ]]; then bunzip2 -c "${cand}.bz2" > "${OVMF}"; break; fi
        done
    fi
    [[ -f "${OVMF}" ]] && QEMU_ARGS=(-drive "if=pflash,format=raw,readonly=on,file=${OVMF}")
fi

echo "[4/4] Starting QEMU. This window is also the system's serial console."
exec "${QEMU}" ${QEMU_ARGS[@]+"${QEMU_ARGS[@]}"} \
    -cdrom "${ISO_FILE}" -boot d \
    -drive "file=${DISK_IMG},format=raw,index=0,media=disk" \
    -netdev user,id=net0 -device e1000,netdev=net0 \
    -m 512M -rtc base=localtime -serial stdio
