// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "pe_loader.hpp"
#include <cstdio>
#include <vector>
#include <cstring>

// Synthesizes a minimal valid PE32+ executable in memory for self-test verification
static std::vector<uint8_t> buildSyntheticPE64() {
    std::vector<uint8_t> img(0x600, 0);

    auto* dos = reinterpret_cast<BriansWin32::ImageDosHeader*>(img.data());
    dos->e_magic = 0x5A4D;
    dos->e_lfanew = 0x80;

    *reinterpret_cast<uint32_t*>(img.data() + 0x80) = 0x00004550;

    auto* fh = reinterpret_cast<BriansWin32::ImageFileHeader*>(img.data() + 0x84);
    fh->Machine = 0x8664; // AMD64
    fh->NumberOfSections = 2;
    fh->SizeOfOptionalHeader = sizeof(BriansWin32::ImageOptionalHeader64);

    auto* opt = reinterpret_cast<BriansWin32::ImageOptionalHeader64*>(img.data() + 0x84 + sizeof(BriansWin32::ImageFileHeader));
    opt->Magic = 0x020B;
    opt->ImageBase = 0x0000000140000000ULL;
    opt->AddressOfEntryPoint = 0x1000;
    opt->SizeOfImage = 0x3000;
    opt->Subsystem = 3; // Console
    opt->NumberOfRvaAndSizes = 16;

    size_t secOff = 0x84 + sizeof(BriansWin32::ImageFileHeader) + sizeof(BriansWin32::ImageOptionalHeader64);
    auto* secText = reinterpret_cast<BriansWin32::ImageSectionHeader*>(img.data() + secOff);
    std::memcpy(secText->Name, ".text", 5);
    secText->VirtualAddress = 0x1000;
    secText->VirtualSize = 0x200;
    secText->PointerToRawData = 0x200;
    secText->SizeOfRawData = 0x200;

    auto* secRdata = secText + 1;
    std::memcpy(secRdata->Name, ".rdata", 6);
    secRdata->VirtualAddress = 0x2000;
    secRdata->VirtualSize = 0x200;
    secRdata->PointerToRawData = 0x400;
    secRdata->SizeOfRawData = 0x200;

    return img;
}

int main(int argc, char** argv) {
    BriansWin32::PEImageInfo info = (argc > 1)
        ? BriansWin32::PELoader::parseFile(argv[1])
        : BriansWin32::PELoader::parseBuffer(buildSyntheticPE64());

    if (!info.valid) {
        std::fprintf(stderr, "[PE32+ Error] %s\n", info.error.c_str());
        return 1;
    }

    std::printf("PE32+ Image Verified | Machine: 0x%04X | ImageBase: 0x%llX | EntryRVA: 0x%X\n",
                info.machine, static_cast<unsigned long long>(info.imageBase), info.entryPointRva);
    for (const auto& s : info.sections) {
        std::printf("  Section %-8s | VA: 0x%06X | VSize: 0x%06X | RawOff: 0x%06X\n",
                    s.name.c_str(), s.virtualAddress, s.virtualSize, s.rawDataOffset);
    }
    for (const auto& imp : info.imports) {
        std::printf("  Import DLL: %s (%zu functions)\n", imp.dllName.c_str(), imp.functions.size());
        for (const auto& fn : imp.functions) {
            std::printf("    -> %s\n", fn.c_str());
        }
    }
    return 0;
}
