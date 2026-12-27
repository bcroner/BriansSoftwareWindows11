// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "pe_exec.hpp"
#include "ramfs.hpp"
#include "pmm.hpp"
#include "keyboard.hpp"

namespace {

#pragma pack(push, 1)
struct DosHeader {
    uint16_t e_magic;
    uint8_t  e_pad[58];
    uint32_t e_lfanew;
};

struct FileHeader {
    uint16_t Machine;
    uint16_t NumberOfSections;
    uint32_t TimeDateStamp;
    uint32_t PointerToSymbolTable;
    uint32_t NumberOfSymbols;
    uint16_t SizeOfOptionalHeader;
    uint16_t Characteristics;
};

struct DataDir {
    uint32_t VirtualAddress;
    uint32_t Size;
};

struct OptionalHeader64 {
    uint16_t Magic;
    uint8_t  MajorLinkerVersion;
    uint8_t  MinorLinkerVersion;
    uint32_t SizeOfCode;
    uint32_t SizeOfInitializedData;
    uint32_t SizeOfUninitializedData;
    uint32_t AddressOfEntryPoint;
    uint32_t BaseOfCode;
    uint64_t ImageBase;
    uint32_t SectionAlignment;
    uint32_t FileAlignment;
    uint16_t MajorOperatingSystemVersion;
    uint16_t MinorOperatingSystemVersion;
    uint16_t MajorImageVersion;
    uint16_t MinorImageVersion;
    uint16_t MajorSubsystemVersion;
    uint16_t MinorSubsystemVersion;
    uint32_t Win32VersionValue;
    uint32_t SizeOfImage;
    uint32_t SizeOfHeaders;
    uint32_t CheckSum;
    uint16_t Subsystem;
    uint16_t DllCharacteristics;
    uint64_t SizeOfStackReserve;
    uint64_t SizeOfStackCommit;
    uint64_t SizeOfHeapReserve;
    uint64_t SizeOfHeapCommit;
    uint32_t LoaderFlags;
    uint32_t NumberOfRvaAndSizes;
    DataDir  DataDirectory[16];
};

struct SectionHeader {
    char     Name[8];
    uint32_t VirtualSize;
    uint32_t VirtualAddress;
    uint32_t SizeOfRawData;
    uint32_t PointerToRawData;
    uint32_t PointerToRelocations;
    uint32_t PointerToLinenumbers;
    uint16_t NumberOfRelocations;
    uint16_t NumberOfLinenumbers;
    uint32_t Characteristics;
};

struct ImportDesc {
    uint32_t OriginalFirstThunk;
    uint32_t TimeDateStamp;
    uint32_t ForwarderChain;
    uint32_t Name;
    uint32_t FirstThunk;
};
#pragma pack(pop)

extern "C" __attribute__((ms_abi)) void win32_WriteConsoleText(const char* text) {
    if (text) {
        BriansKernel::console_print(text);
    }
}

extern "C" __attribute__((ms_abi)) uint64_t win32_GetTickCount64() {
    uint32_t lo, hi;
    asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return (static_cast<uint64_t>(hi) << 32) | lo;
}

bool str_eq(const char* a, const char* b) {
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) return false;
        ++i;
    }
    return a[i] == b[i];
}

void mem_zero(void* dst, size_t n) {
    auto* p = static_cast<uint8_t*>(dst);
    for (size_t i = 0; i < n; ++i) p[i] = 0;
}

void mem_copy(void* dst, const void* src, size_t n) {
    auto* d = static_cast<uint8_t*>(dst);
    const auto* s = static_cast<const uint8_t*>(src);
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
}

uint64_t resolve_win32_symbol(const char* funcName) {
    if (str_eq(funcName, "WriteConsoleText")) {
        return reinterpret_cast<uint64_t>(&win32_WriteConsoleText);
    }
    if (str_eq(funcName, "GetTickCount64")) {
        return reinterpret_cast<uint64_t>(&win32_GetTickCount64);
    }
    return 0;
}

} // namespace

namespace BriansKernel {

void pe_install_sample_exe() {
    constexpr size_t EXE_SIZE = 0x600;
    auto* buf = static_cast<uint8_t*>(kmalloc(EXE_SIZE));
    if (!buf) return;
    mem_zero(buf, EXE_SIZE);

    auto* dos = reinterpret_cast<DosHeader*>(buf);
    dos->e_magic = 0x5A4D;
    dos->e_lfanew = 0x80;

    *reinterpret_cast<uint32_t*>(buf + 0x80) = 0x00004550;

    auto* fh = reinterpret_cast<FileHeader*>(buf + 0x84);
    fh->Machine = 0x8664;
    fh->NumberOfSections = 2;
    fh->SizeOfOptionalHeader = sizeof(OptionalHeader64);
    fh->Characteristics = 0x0022;

    auto* opt = reinterpret_cast<OptionalHeader64*>(buf + 0x84 + sizeof(FileHeader));
    opt->Magic = 0x020B;
    opt->AddressOfEntryPoint = 0x1000;
    opt->BaseOfCode = 0x1000;
    opt->ImageBase = 0x0000000140000000ULL;
    opt->SectionAlignment = 0x1000;
    opt->FileAlignment = 0x200;
    opt->SizeOfImage = 0x3000;
    opt->SizeOfHeaders = 0x200;
    opt->Subsystem = 3;
    opt->NumberOfRvaAndSizes = 16;
    opt->DataDirectory[1].VirtualAddress = 0x2000;
    opt->DataDirectory[1].Size = sizeof(ImportDesc) * 2;

    size_t secOff = 0x84 + sizeof(FileHeader) + sizeof(OptionalHeader64);
    auto* secText = reinterpret_cast<SectionHeader*>(buf + secOff);
    mem_copy(secText->Name, ".text", 5);
    secText->VirtualSize = 0x100;
    secText->VirtualAddress = 0x1000;
    secText->SizeOfRawData = 0x200;
    secText->PointerToRawData = 0x200;
    secText->Characteristics = 0x60000020;

    auto* secRdata = secText + 1;
    mem_copy(secRdata->Name, ".rdata", 6);
    secRdata->VirtualSize = 0x100;
    secRdata->VirtualAddress = 0x2000;
    secRdata->SizeOfRawData = 0x200;
    secRdata->PointerToRawData = 0x400;
    secRdata->Characteristics = 0x40000040;

    auto* imp = reinterpret_cast<ImportDesc*>(buf + 0x400);
    imp->OriginalFirstThunk = 0x2030;
    imp->Name = 0x2040;
    imp->FirstThunk = 0x2030;

    *reinterpret_cast<uint64_t*>(buf + 0x430) = 0x2050;
    mem_copy(buf + 0x440, "kernel32.dll", 13);
    mem_copy(buf + 0x452, "WriteConsoleText", 17);

    const char* msg = "[hello.exe PE32+] Executed native x86_64 Win32 binary via kernel IAT!\n";
    size_t msgLen = 0;
    while (msg[msgLen] != '\0') ++msgLen;
    mem_copy(buf + 0x470, msg, msgLen + 1);

    uint8_t code[] = {
        0x48, 0x83, 0xEC, 0x28,
        0x48, 0x8D, 0x0D, 0x65, 0x10, 0x00, 0x00,
        0xFF, 0x15, 0x1E, 0x10, 0x00, 0x00,
        0x48, 0x83, 0xC4, 0x28,
        0xC3
    };
    mem_copy(buf + 0x200, code, sizeof(code));

    ramfs_write_file(ramfs_cwd(), "hello.exe", buf, EXE_SIZE);
    kfree(buf);
}

bool pe_execute_buffer(const uint8_t* imageData, size_t imageSize) {
    if (!imageData || imageSize < sizeof(DosHeader)) {
        console_print("[PE32+ Error] File too small.\n");
        return false;
    }

    const auto* dos = reinterpret_cast<const DosHeader*>(imageData);
    if (dos->e_magic != 0x5A4D) {
        console_print("[PE32+ Error] Missing MZ header.\n");
        return false;
    }

    uint32_t peSig = *reinterpret_cast<const uint32_t*>(imageData + dos->e_lfanew);
    if (peSig != 0x00004550) {
        console_print("[PE32+ Error] Missing PE\\0\\0 signature.\n");
        return false;
    }

    const auto* fh = reinterpret_cast<const FileHeader*>(imageData + dos->e_lfanew + 4);
    const auto* opt = reinterpret_cast<const OptionalHeader64*>(imageData + dos->e_lfanew + 4 + sizeof(FileHeader));
    if (fh->Machine != 0x8664 || opt->Magic != 0x020B) {
        console_print("[PE32+ Error] Only x86_64 PE32+ binaries are supported.\n");
        return false;
    }

    auto* mappedBase = static_cast<uint8_t*>(kmalloc(opt->SizeOfImage));
    if (!mappedBase) {
        console_print("[PE32+ Error] Out of memory mapping PE image.\n");
        return false;
    }
    mem_zero(mappedBase, opt->SizeOfImage);

    size_t secOff = dos->e_lfanew + 4 + sizeof(FileHeader) + fh->SizeOfOptionalHeader;
    const auto* sections = reinterpret_cast<const SectionHeader*>(imageData + secOff);
    for (uint16_t i = 0; i < fh->NumberOfSections; ++i) {
        if (sections[i].PointerToRawData + sections[i].SizeOfRawData <= imageSize &&
            sections[i].VirtualAddress + sections[i].SizeOfRawData <= opt->SizeOfImage) {
            mem_copy(mappedBase + sections[i].VirtualAddress,
                     imageData + sections[i].PointerToRawData,
                     sections[i].SizeOfRawData);
        }
    }

    if (opt->NumberOfRvaAndSizes > 1 && opt->DataDirectory[1].VirtualAddress != 0) {
        auto* imp = reinterpret_cast<ImportDesc*>(mappedBase + opt->DataDirectory[1].VirtualAddress);
        while (imp->Name != 0 && imp->FirstThunk != 0) {
            const char* dllName = reinterpret_cast<const char*>(mappedBase + imp->Name);
            console_print("[PE32+] Binding IAT imports from ");
            console_print(dllName);
            console_print("...\n");

            auto* thunk = reinterpret_cast<uint64_t*>(mappedBase + imp->FirstThunk);
            while (*thunk != 0) {
                uint64_t hintNameRva = *thunk & 0x7FFFFFFFULL;
                const char* funcName = reinterpret_cast<const char*>(mappedBase + hintNameRva + 2);
                uint64_t resolvedAddr = resolve_win32_symbol(funcName);
                if (resolvedAddr == 0) {
                    console_print("[PE32+ Error] Unresolved symbol: ");
                    console_print(funcName);
                    console_putchar('\n');
                    kfree(mappedBase);
                    return false;
                }
                *thunk = resolvedAddr;
                ++thunk;
            }
            ++imp;
        }
    }

    using EntryPointFn = void (__attribute__((ms_abi)) *)();
    auto entry = reinterpret_cast<EntryPointFn>(mappedBase + opt->AddressOfEntryPoint);
    entry();

    kfree(mappedBase);
    return true;
}

} // namespace BriansKernel
