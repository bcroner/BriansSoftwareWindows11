// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace BriansWin32 {

#pragma pack(push, 1)
struct ImageDosHeader {
    uint16_t e_magic;      // "MZ" = 0x5A4D
    uint8_t  e_pad[58];
    uint32_t e_lfanew;     // Offset to PE signature
};

struct ImageFileHeader {
    uint16_t Machine;              // 0x8664 = AMD64
    uint16_t NumberOfSections;
    uint32_t TimeDateStamp;
    uint32_t PointerToSymbolTable;
    uint32_t NumberOfSymbols;
    uint16_t SizeOfOptionalHeader;
    uint16_t Characteristics;
};

struct ImageDataDirectory {
    uint32_t VirtualAddress;
    uint32_t Size;
};

struct ImageOptionalHeader64 {
    uint16_t Magic;                // 0x020B = PE32+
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
    ImageDataDirectory DataDirectory[16];
};

struct ImageSectionHeader {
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

struct ImageImportDescriptor {
    uint32_t OriginalFirstThunk;
    uint32_t TimeDateStamp;
    uint32_t ForwarderChain;
    uint32_t Name;
    uint32_t FirstThunk;
};
#pragma pack(pop)

struct ParsedSection {
    std::string name;
    uint32_t virtualAddress;
    uint32_t virtualSize;
    uint32_t rawDataOffset;
    uint32_t rawDataSize;
    uint32_t characteristics;
};

struct ParsedImport {
    std::string dllName;
    std::vector<std::string> functions;
};

struct PEImageInfo {
    bool valid = false;
    std::string error;
    uint16_t machine = 0;
    uint64_t imageBase = 0;
    uint32_t entryPointRva = 0;
    uint32_t sizeOfImage = 0;
    uint16_t subsystem = 0;
    std::vector<ParsedSection> sections;
    std::vector<ParsedImport> imports;
};

class PELoader {
public:
    static PEImageInfo parseFile(const std::string& path);
    static PEImageInfo parseBuffer(const std::vector<uint8_t>& buffer);
    static uint32_t rvaToFileOffset(uint32_t rva, const std::vector<ParsedSection>& sections);
};

} // namespace BriansWin32
