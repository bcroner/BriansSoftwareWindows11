// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "pe_loader.hpp"
#include <filesystem>
#include <fstream>
#include <cstring>

namespace BriansWin32 {

namespace {
// Reads a name without running past the end of a truncated or damaged file.
std::string readName(const std::vector<uint8_t>& buffer, size_t offset) {
    std::string out;
    while (offset < buffer.size() && buffer[offset] != 0 && out.size() < 512) out += static_cast<char>(buffer[offset++]);
    return out;
}
} // namespace

uint32_t PELoader::rvaToFileOffset(uint32_t rva, const std::vector<ParsedSection>& sections) {
    for (const auto& sec : sections) {
        // Only bytes that exist in the file count; the rest of a section is zero-filled.
        uint32_t span = sec.rawDataSize;
        if (rva >= sec.virtualAddress && rva - sec.virtualAddress < span) {
            return sec.rawDataOffset + (rva - sec.virtualAddress);
        }
    }
    return 0;
}

PEImageInfo PELoader::parseFile(const std::string& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        PEImageInfo info;
        info.error = "Unable to open PE file: " + path;
        return info;
    }

    std::streamsize size = file.tellg();
    file.seekg(0, std::ios::beg);

    std::error_code ec;
    if (size < 0 || !std::filesystem::is_regular_file(path, ec)) { // a folder reports a nonsense size
        PEImageInfo info;
        info.error = "Unable to read PE file: " + path;
        return info;
    }
    std::vector<uint8_t> buffer(static_cast<size_t>(size));
    if (!file.read(reinterpret_cast<char*>(buffer.data()), size)) {
        PEImageInfo info;
        info.error = "Failed reading PE file bytes.";
        return info;
    }

    return parseBuffer(buffer);
}

PEImageInfo PELoader::parseBuffer(const std::vector<uint8_t>& buffer) {
    PEImageInfo info;
    if (buffer.size() < sizeof(ImageDosHeader)) {
        info.error = "File too small for DOS header.";
        return info;
    }

    const auto* dos = reinterpret_cast<const ImageDosHeader*>(buffer.data());
    if (dos->e_magic != 0x5A4D) { // "MZ"
        info.error = "Invalid DOS MZ signature.";
        return info;
    }

    if (static_cast<size_t>(dos->e_lfanew) + 4 + sizeof(ImageFileHeader) > buffer.size()) {
        info.error = "Truncated PE header offset.";
        return info;
    }

    uint32_t peSig = *reinterpret_cast<const uint32_t*>(buffer.data() + dos->e_lfanew);
    if (peSig != 0x00004550) { // "PE\0\0"
        info.error = "Invalid PE\\0\\0 signature.";
        return info;
    }

    const auto* fileHdr = reinterpret_cast<const ImageFileHeader*>(buffer.data() + dos->e_lfanew + 4);
    info.machine = fileHdr->Machine;

    const size_t optOffset = static_cast<size_t>(dos->e_lfanew) + 4 + sizeof(ImageFileHeader);
    if (optOffset + sizeof(ImageOptionalHeader64) > buffer.size()) {
        info.error = "Truncated PE32+ Optional Header.";
        return info;
    }

    const auto* optHdr = reinterpret_cast<const ImageOptionalHeader64*>(buffer.data() + optOffset);
    if (optHdr->Magic != 0x020B) {
        info.error = "Unsupported PE magic (expected PE32+ 0x020B).";
        return info;
    }

    info.imageBase = optHdr->ImageBase;
    info.entryPointRva = optHdr->AddressOfEntryPoint;
    info.sizeOfImage = optHdr->SizeOfImage;
    info.subsystem = optHdr->Subsystem;

    const size_t secTableOffset = optOffset + fileHdr->SizeOfOptionalHeader;
    for (uint16_t i = 0; i < fileHdr->NumberOfSections; ++i) {
        size_t entryOff = secTableOffset + i * sizeof(ImageSectionHeader);
        if (entryOff + sizeof(ImageSectionHeader) > buffer.size()) break;

        const auto* sec = reinterpret_cast<const ImageSectionHeader*>(buffer.data() + entryOff);
        char nameBuf[9] = {};
        std::memcpy(nameBuf, sec->Name, 8);

        info.sections.push_back(ParsedSection{
            std::string(nameBuf),
            sec->VirtualAddress,
            sec->VirtualSize,
            sec->PointerToRawData,
            sec->SizeOfRawData,
            sec->Characteristics
        });
    }

    // Parse Import Directory (DataDirectory[1])
    if (optHdr->NumberOfRvaAndSizes > 1 && optHdr->DataDirectory[1].VirtualAddress != 0) {
        uint32_t importOff = rvaToFileOffset(optHdr->DataDirectory[1].VirtualAddress, info.sections);
        while (importOff != 0 && importOff + sizeof(ImageImportDescriptor) <= buffer.size() && info.imports.size() < 1024) {
            const auto* desc = reinterpret_cast<const ImageImportDescriptor*>(buffer.data() + importOff);
            if (desc->Name == 0 && desc->FirstThunk == 0) break;

            uint32_t nameOff = rvaToFileOffset(desc->Name, info.sections);
            ParsedImport imp;
            if (nameOff > 0 && nameOff < buffer.size()) {
                imp.dllName = readName(buffer, nameOff);
            }

            uint32_t thunkRva = desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk;
            uint32_t thunkOff = rvaToFileOffset(thunkRva, info.sections);
            while (thunkOff > 0 && thunkOff + sizeof(uint64_t) <= buffer.size() && imp.functions.size() < 65536) {
                uint64_t thunkData = *reinterpret_cast<const uint64_t*>(buffer.data() + thunkOff);
                if (thunkData == 0) break;

                if (thunkData & (1ULL << 63)) {
                    imp.functions.push_back("Ordinal#" + std::to_string(thunkData & 0xFFFF));
                } else {
                    uint32_t hintNameOff = rvaToFileOffset(static_cast<uint32_t>(thunkData & 0x7FFFFFFF), info.sections);
                    if (hintNameOff > 0 && hintNameOff + 2 < buffer.size()) {
                        imp.functions.push_back(readName(buffer, hintNameOff + 2));
                    }
                }
                thunkOff += sizeof(uint64_t);
            }

            info.imports.push_back(std::move(imp));
            importOff += sizeof(ImageImportDescriptor);
        }
    }

    info.valid = true;
    return info;
}

} // namespace BriansWin32
