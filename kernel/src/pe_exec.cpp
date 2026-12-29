// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "pe_exec.hpp"
#include "ramfs.hpp"
#include "pmm.hpp"
#include "vmm.hpp"
#include "scheduler.hpp"
#include "usermode.hpp"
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

void print_hex64(uint64_t val) {
    const char* hex = "0123456789ABCDEF";
    BriansKernel::console_print("0x");
    for (int shift = 60; shift >= 0; shift -= 4) {
        BriansKernel::console_putchar(hex[(val >> shift) & 0xF]);
    }
}

uint64_t build_ring3_thunk(uint8_t* physThunkPage, uint64_t virtThunkBase, size_t& offset, const char* funcName) {
    uint64_t virtEntry = virtThunkBase + offset;
    if (str_eq(funcName, "WriteConsoleText")) {
        uint8_t code[] = { 0x48, 0x89, 0xCF, 0xB8, 0x01, 0x00, 0x00, 0x00, 0x0F, 0x05, 0xC3 };
        mem_copy(physThunkPage + offset, code, sizeof(code));
        offset += 16;
        return virtEntry;
    }
    if (str_eq(funcName, "GetSystemTicks")) {
        uint8_t code[] = { 0xB8, 0x02, 0x00, 0x00, 0x00, 0x0F, 0x05, 0xC3 };
        mem_copy(physThunkPage + offset, code, sizeof(code));
        offset += 16;
        return virtEntry;
    }
    if (str_eq(funcName, "ReadFat32File")) {
        // Win64 (RCX, RDX, R8) -> SysV (RDI, RSI, RDX); EAX = 3; syscall; ret
        uint8_t code[] = {
            0x48, 0x89, 0xCF,       // mov rdi, rcx
            0x48, 0x89, 0xD6,       // mov rsi, rdx
            0x4C, 0x89, 0xC2,       // mov rdx, r8
            0xB8, 0x03, 0x00, 0x00, 0x00,
            0x0F, 0x05, 0xC3
        };
        mem_copy(physThunkPage + offset, code, sizeof(code));
        offset += 32;
        return virtEntry;
    }
    if (str_eq(funcName, "WriteFat32File")) {
        // Win64 (RCX, RDX, R8) -> SysV (RDI, RSI, RDX); EAX = 4; syscall; ret
        uint8_t code[] = {
            0x48, 0x89, 0xCF,
            0x48, 0x89, 0xD6,
            0x4C, 0x89, 0xC2,
            0xB8, 0x04, 0x00, 0x00, 0x00,
            0x0F, 0x05, 0xC3
        };
        mem_copy(physThunkPage + offset, code, sizeof(code));
        offset += 32;
        return virtEntry;
    }
    if (str_eq(funcName, "DnsLookupHost")) {
        // Win64 (RCX, RDX) -> SysV (RDI, RSI); EAX = 5; syscall; ret
        uint8_t code[] = {
            0x48, 0x89, 0xCF,
            0x48, 0x89, 0xD6,
            0xB8, 0x05, 0x00, 0x00, 0x00,
            0x0F, 0x05, 0xC3
        };
        mem_copy(physThunkPage + offset, code, sizeof(code));
        offset += 16;
        return virtEntry;
    }
    if (str_eq(funcName, "CreateUserWindow")) {
        // Win64 (RCX, RDX, R8) -> SysV (RDI, RSI, RDX); EAX = 7; syscall; ret
        uint8_t code[] = {
            0x48, 0x89, 0xCF,
            0x48, 0x89, 0xD6,
            0x4C, 0x89, 0xC2,
            0xB8, 0x07, 0x00, 0x00, 0x00,
            0x0F, 0x05, 0xC3
        };
        mem_copy(physThunkPage + offset, code, sizeof(code));
        offset += 32;
        return virtEntry;
    }
    if (str_eq(funcName, "DrawWindowText")) {
        // Win64 (RCX, RDX, R8, R9, [rsp+0x28]) -> (RDI, RSI, RDX, R8, R9); EAX = 8; syscall; ret
        uint8_t code[] = {
            0x48, 0x89, 0xCF,             // mov rdi, rcx
            0x48, 0x89, 0xD6,             // mov rsi, rdx
            0x4C, 0x89, 0xC2,             // mov rdx, r8
            0x4D, 0x89, 0xC8,             // mov r8, r9
            0x4C, 0x8B, 0x4C, 0x24, 0x28, // mov r9, [rsp+0x28]
            0xB8, 0x08, 0x00, 0x00, 0x00,
            0x0F, 0x05, 0xC3
        };
        mem_copy(physThunkPage + offset, code, sizeof(code));
        offset += 32;
        return virtEntry;
    }
    if (str_eq(funcName, "FillWindowRect")) {
        // Win64 (RCX=hwnd, RDX=x, R8=y, R9=w, [rsp+0x28]=h, [rsp+0x30]=color)
        // Pack h<<32 | w into R8; color into R9; EAX = 9; syscall; ret
        uint8_t code[] = {
            0x48, 0x89, 0xCF,             // mov rdi, rcx
            0x48, 0x89, 0xD6,             // mov rsi, rdx
            0x4C, 0x89, 0xC2,             // mov rdx, r8
            0x44, 0x89, 0xC8,             // mov eax, r9d (w)
            0x4C, 0x8B, 0x44, 0x24, 0x28, // mov r8, [rsp+0x28] (h)
            0x49, 0xC1, 0xE0, 0x20,       // shl r8, 32
            0x49, 0x09, 0xC0,             // or r8, rax
            0x4C, 0x8B, 0x4C, 0x24, 0x30, // mov r9, [rsp+0x30] (color)
            0xB8, 0x09, 0x00, 0x00, 0x00,
            0x0F, 0x05, 0xC3
        };
        mem_copy(physThunkPage + offset, code, sizeof(code));
        offset += 48;
        return virtEntry;
    }
    if (str_eq(funcName, "SleepTicks")) {
        // Win64 (RCX) -> SysV (RDI); EAX = 10; syscall; ret
        uint8_t code[] = {
            0x48, 0x89, 0xCF,
            0xB8, 0x0A, 0x00, 0x00, 0x00,
            0x0F, 0x05, 0xC3
        };
        mem_copy(physThunkPage + offset, code, sizeof(code));
        offset += 16;
        return virtEntry;
    }
    if (str_eq(funcName, "HttpGetHost")) {
        // Win64 (RCX) -> SysV (RDI); EAX = 6; syscall; ret
        uint8_t code[] = {
            0x48, 0x89, 0xCF,
            0xB8, 0x06, 0x00, 0x00, 0x00,
            0x0F, 0x05, 0xC3
        };
        mem_copy(physThunkPage + offset, code, sizeof(code));
        offset += 16;
        return virtEntry;
    }
    if (str_eq(funcName, "ExitProcess")) {
        uint8_t code[] = { 0x48, 0x89, 0xCF, 0x31, 0xC0, 0x0F, 0x05 };
        mem_copy(physThunkPage + offset, code, sizeof(code));
        offset += 16;
        return virtEntry;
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
    imp->Name = 0x2048;
    imp->FirstThunk = 0x2030;

    *reinterpret_cast<uint64_t*>(buf + 0x430) = 0x2058;
    *reinterpret_cast<uint64_t*>(buf + 0x438) = 0x2070;
    mem_copy(buf + 0x448, "kernel32.dll", 13);
    mem_copy(buf + 0x45A, "WriteConsoleText", 17);
    mem_copy(buf + 0x472, "ExitProcess", 12);

    const char* msg = "[hello.exe @ VA 0x140001000] Running in isolated CR3 + CPL=3 Ring-3!\n";
    size_t msgLen = 0;
    while (msg[msgLen] != '\0') ++msgLen;
    mem_copy(buf + 0x488, msg, msgLen + 1);

    uint8_t code[] = {
        0x48, 0x83, 0xEC, 0x28,
        0x48, 0x8D, 0x0D, 0x7D, 0x10, 0x00, 0x00,
        0xFF, 0x15, 0x1F, 0x10, 0x00, 0x00,
        0x31, 0xC9,
        0xFF, 0x15, 0x1F, 0x10, 0x00, 0x00
    };
    mem_copy(buf + 0x200, code, sizeof(code));

    ramfs_write_file(ramfs_cwd(), "hello.exe", buf, EXE_SIZE);
    kfree(buf);
}

bool pe_execute_buffer(const uint8_t* imageData, size_t imageSize) {
    if (!imageData || imageSize < sizeof(DosHeader)) return false;

    const auto* dos = reinterpret_cast<const DosHeader*>(imageData);
    if (dos->e_magic != 0x5A4D) return false;

    uint32_t peSig = *reinterpret_cast<const uint32_t*>(imageData + dos->e_lfanew);
    if (peSig != 0x00004550) return false;

    const auto* fh = reinterpret_cast<const FileHeader*>(imageData + dos->e_lfanew + 4);
    const auto* opt = reinterpret_cast<const OptionalHeader64*>(imageData + dos->e_lfanew + 4 + sizeof(FileHeader));
    if (fh->Machine != 0x8664 || opt->Magic != 0x020B) return false;

    AddressSpace* procSpace = vmm_create_process_space();
    if (!procSpace) {
        console_print("[VMM Error] Failed to allocate per-process CR3 page tables.\n");
        return false;
    }

    uint64_t imageBase = opt->ImageBase ? opt->ImageBase : 0x0000000140000000ULL;
    size_t numPages = (opt->SizeOfImage + 4095) / 4096;
    if (numPages > 32) numPages = 32;

    void* physPages[32] = {};
    for (size_t p = 0; p < numPages; ++p) {
        physPages[p] = pmm_alloc_page();
        if (!physPages[p]) {
            vmm_destroy_process_space(procSpace);
            return false;
        }
        mem_zero(physPages[p], 4096);
        vmm_map_user_page(procSpace, imageBase + p * 4096,
                          reinterpret_cast<uint64_t>(physPages[p]), true);
    }

    auto write_image_bytes = [&](uint32_t rva, const void* src, size_t len) {
        const auto* s = static_cast<const uint8_t*>(src);
        for (size_t i = 0; i < len; ++i) {
            uint32_t off = rva + static_cast<uint32_t>(i);
            size_t pageIdx = off / 4096;
            size_t pageOff = off % 4096;
            if (pageIdx < numPages) {
                static_cast<uint8_t*>(physPages[pageIdx])[pageOff] = s[i];
            }
        }
    };

    auto read_image_u64 = [&](uint32_t rva) -> uint64_t {
        uint64_t val = 0;
        for (size_t b = 0; b < 8; ++b) {
            uint32_t off = rva + static_cast<uint32_t>(b);
            size_t pageIdx = off / 4096;
            size_t pageOff = off % 4096;
            if (pageIdx >= numPages) return 0;
            uint64_t byteVal = static_cast<uint8_t*>(physPages[pageIdx])[pageOff];
            val |= (byteVal << (b * 8));
        }
        return val;
    };

    auto read_image_cstr = [&](uint32_t rva, char* out, size_t maxLen) {
        for (size_t i = 0; i + 1 < maxLen; ++i) {
            uint32_t off = rva + static_cast<uint32_t>(i);
            size_t pageIdx = off / 4096;
            size_t pageOff = off % 4096;
            if (pageIdx >= numPages) { out[i] = '\0'; return; }
            char c = static_cast<char>(static_cast<uint8_t*>(physPages[pageIdx])[pageOff]);
            out[i] = c;
            if (c == '\0') return;
        }
        out[maxLen - 1] = '\0';
    };

    size_t secOff = dos->e_lfanew + 4 + sizeof(FileHeader) + fh->SizeOfOptionalHeader;
    const auto* sections = reinterpret_cast<const SectionHeader*>(imageData + secOff);
    for (uint16_t i = 0; i < fh->NumberOfSections; ++i) {
        if (sections[i].PointerToRawData + sections[i].SizeOfRawData <= imageSize) {
            write_image_bytes(sections[i].VirtualAddress,
                              imageData + sections[i].PointerToRawData,
                              sections[i].SizeOfRawData);
        }
    }

    void* physThunkPage = pmm_alloc_page();
    void* physStackPage = pmm_alloc_page();
    mem_zero(physThunkPage, 4096);
    mem_zero(physStackPage, 4096);

    uint64_t virtThunkBase = imageBase + (numPages + 1) * 4096;
    uint64_t virtStackBase = imageBase + (numPages + 3) * 4096;
    vmm_map_user_page(procSpace, virtThunkBase, reinterpret_cast<uint64_t>(physThunkPage), false);
    vmm_map_user_page(procSpace, virtStackBase, reinterpret_cast<uint64_t>(physStackPage), true);

    size_t thunkOff = 0;
    if (opt->NumberOfRvaAndSizes > 1 && opt->DataDirectory[1].VirtualAddress != 0) {
        uint32_t impRva = opt->DataDirectory[1].VirtualAddress;
        while (true) {
            uint32_t nameRva = static_cast<uint32_t>(read_image_u64(impRva + 12) & 0xFFFFFFFF);
            uint32_t iatRva  = static_cast<uint32_t>(read_image_u64(impRva + 16) & 0xFFFFFFFF);
            if (nameRva == 0 && iatRva == 0) break;

            uint32_t oftRva = static_cast<uint32_t>(read_image_u64(impRva) & 0xFFFFFFFF);
            uint32_t curLookup = oftRva ? oftRva : iatRva;
            uint32_t curIat = iatRva;
            while (true) {
                uint64_t entry = read_image_u64(curLookup);
                if (entry == 0) break;
                char funcName[64];
                read_image_cstr(static_cast<uint32_t>(entry & 0x7FFFFFFFULL) + 2, funcName, sizeof(funcName));
                uint64_t bridge = build_ring3_thunk(static_cast<uint8_t*>(physThunkPage), virtThunkBase, thunkOff, funcName);
                if (bridge == 0) {
                    console_print("[PE32+ Error] Unresolved symbol: ");
                    console_print(funcName);
                    console_putchar('\n');
                    return false;
                }
                write_image_bytes(curIat, &bridge, sizeof(uint64_t));
                curLookup += 8;
                curIat += 8;
            }
            impRva += sizeof(ImportDesc);
        }
    }

    console_print("[VMM] Isolated CR3 PML4=");
    print_hex64(procSpace->pml4Phys);
    console_print(" | Entry=");
    print_hex64(imageBase + opt->AddressOfEntryPoint);
    console_putchar('\n');

    uint64_t savedKernelCr3 = vmm_get_kernel_cr3();
    scheduler_set_current_cr3(procSpace->pml4Phys);
    vmm_switch_cr3(procSpace->pml4Phys);

    usermode_exec_entry(imageBase + opt->AddressOfEntryPoint, virtStackBase + 4088);

    vmm_switch_cr3(savedKernelCr3);

    pmm_free_page(physStackPage);
    pmm_free_page(physThunkPage);
    for (size_t p = 0; p < numPages; ++p) pmm_free_page(physPages[p]);
    vmm_destroy_process_space(procSpace);

    return true;
}

} // namespace BriansKernel

namespace BriansKernel {

uint32_t pe_spawn_background(const char* procName, const uint8_t* imageData, size_t imageSize) {
    if (!imageData || imageSize < sizeof(DosHeader)) return 0;

    const auto* dos = reinterpret_cast<const DosHeader*>(imageData);
    if (dos->e_magic != 0x5A4D) return 0;
    uint32_t peSig = *reinterpret_cast<const uint32_t*>(imageData + dos->e_lfanew);
    if (peSig != 0x00004550) return 0;

    const auto* fh = reinterpret_cast<const FileHeader*>(imageData + dos->e_lfanew + 4);
    const auto* opt = reinterpret_cast<const OptionalHeader64*>(imageData + dos->e_lfanew + 4 + sizeof(FileHeader));
    if (fh->Machine != 0x8664 || opt->Magic != 0x020B) return 0;

    AddressSpace* procSpace = vmm_create_process_space();
    if (!procSpace) return 0;

    uint64_t imageBase = opt->ImageBase ? opt->ImageBase : 0x0000000140000000ULL;
    size_t numPages = (opt->SizeOfImage + 4095) / 4096;
    if (numPages > 32) numPages = 32;

    void* ownedPages[36] = {};
    size_t ownedCount = 0;

    void* physPages[32] = {};
    for (size_t p = 0; p < numPages; ++p) {
        physPages[p] = pmm_alloc_page();
        if (!physPages[p]) {
            vmm_destroy_process_space(procSpace);
            return 0;
        }
        mem_zero(physPages[p], 4096);
        ownedPages[ownedCount++] = physPages[p];
        vmm_map_user_page(procSpace, imageBase + p * 4096,
                          reinterpret_cast<uint64_t>(physPages[p]), true);
    }

    auto write_image_bytes = [&](uint32_t rva, const void* src, size_t len) {
        const auto* s = static_cast<const uint8_t*>(src);
        for (size_t i = 0; i < len; ++i) {
            uint32_t off = rva + static_cast<uint32_t>(i);
            size_t pageIdx = off / 4096;
            size_t pageOff = off % 4096;
            if (pageIdx < numPages) {
                static_cast<uint8_t*>(physPages[pageIdx])[pageOff] = s[i];
            }
        }
    };

    auto read_image_u64 = [&](uint32_t rva) -> uint64_t {
        uint64_t val = 0;
        for (size_t b = 0; b < 8; ++b) {
            uint32_t off = rva + static_cast<uint32_t>(b);
            size_t pageIdx = off / 4096;
            size_t pageOff = off % 4096;
            if (pageIdx >= numPages) return 0;
            uint64_t byteVal = static_cast<uint8_t*>(physPages[pageIdx])[pageOff];
            val |= (byteVal << (b * 8));
        }
        return val;
    };

    auto read_image_cstr = [&](uint32_t rva, char* out, size_t maxLen) {
        for (size_t i = 0; i + 1 < maxLen; ++i) {
            uint32_t off = rva + static_cast<uint32_t>(i);
            size_t pageIdx = off / 4096;
            size_t pageOff = off % 4096;
            if (pageIdx >= numPages) { out[i] = '\0'; return; }
            char c = static_cast<char>(static_cast<uint8_t*>(physPages[pageIdx])[pageOff]);
            out[i] = c;
            if (c == '\0') return;
        }
        out[maxLen - 1] = '\0';
    };

    size_t secOff = dos->e_lfanew + 4 + sizeof(FileHeader) + fh->SizeOfOptionalHeader;
    const auto* sections = reinterpret_cast<const SectionHeader*>(imageData + secOff);
    for (uint16_t i = 0; i < fh->NumberOfSections; ++i) {
        if (sections[i].PointerToRawData + sections[i].SizeOfRawData <= imageSize) {
            write_image_bytes(sections[i].VirtualAddress,
                              imageData + sections[i].PointerToRawData,
                              sections[i].SizeOfRawData);
        }
    }

    void* physThunkPage = pmm_alloc_page();
    void* physStackPage = pmm_alloc_page();
    mem_zero(physThunkPage, 4096);
    mem_zero(physStackPage, 4096);
    ownedPages[ownedCount++] = physThunkPage;
    ownedPages[ownedCount++] = physStackPage;

    uint64_t virtThunkBase = imageBase + (numPages + 1) * 4096;
    uint64_t virtStackBase = imageBase + (numPages + 3) * 4096;
    vmm_map_user_page(procSpace, virtThunkBase, reinterpret_cast<uint64_t>(physThunkPage), false);
    vmm_map_user_page(procSpace, virtStackBase, reinterpret_cast<uint64_t>(physStackPage), true);

    size_t thunkOff = 0;
    if (opt->NumberOfRvaAndSizes > 1 && opt->DataDirectory[1].VirtualAddress != 0) {
        uint32_t impRva = opt->DataDirectory[1].VirtualAddress;
        while (true) {
            uint32_t oftRva  = static_cast<uint32_t>(read_image_u64(impRva) & 0xFFFFFFFF);
            uint32_t nameRva = static_cast<uint32_t>(read_image_u64(impRva + 12) & 0xFFFFFFFF);
            uint32_t iatRva  = static_cast<uint32_t>(read_image_u64(impRva + 16) & 0xFFFFFFFF);
            if (nameRva == 0 && iatRva == 0) break;

            uint32_t curLookup = oftRva ? oftRva : iatRva;
            uint32_t curIat = iatRva;
            while (true) {
                uint64_t entry = read_image_u64(curLookup);
                if (entry == 0) break;
                char funcName[64];
                read_image_cstr(static_cast<uint32_t>(entry & 0x7FFFFFFFULL) + 2, funcName, sizeof(funcName));
                uint64_t bridge = 0;
                if (str_eq(funcName, "ExitProcess")) {
                    // Background Ring-3 processes call SYS_EXIT_BG_PROCESS (99)
                    bridge = virtThunkBase + thunkOff;
                    uint8_t code[] = { 0xB8, 0x63, 0x00, 0x00, 0x00, 0x0F, 0x05 };
                    mem_copy(static_cast<uint8_t*>(physThunkPage) + thunkOff, code, sizeof(code));
                    thunkOff += 16;
                } else {
                    bridge = build_ring3_thunk(static_cast<uint8_t*>(physThunkPage), virtThunkBase, thunkOff, funcName);
                }
                if (bridge == 0) return 0;
                write_image_bytes(curIat, &bridge, sizeof(uint64_t));
                curLookup += 8;
                curIat += 8;
            }
            impRva += sizeof(ImportDesc);
        }
    }

    return scheduler_spawn_ring3(procName, imageBase + opt->AddressOfEntryPoint,
                                 virtStackBase + 4088, procSpace, ownedPages, ownedCount);
}

} // namespace BriansKernel
