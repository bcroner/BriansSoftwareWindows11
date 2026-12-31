// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "pe_exec.hpp"
#include "kutil.hpp"
#include "pmm.hpp"
#include "process.hpp"
#include "scheduler.hpp"
#include "terminal.hpp"

using namespace BriansAbi;

namespace {

using namespace BriansKernel;

struct [[gnu::packed]] FileHeader {
    uint16_t machine, sections;
    uint32_t timestamp, symbols, symbolCount;
    uint16_t optionalSize, characteristics;
};
struct [[gnu::packed]] DataDir { uint32_t rva, size; };
struct [[gnu::packed]] OptionalHeader64 {
    uint16_t magic;
    uint8_t  linkerMajor, linkerMinor;
    uint32_t codeSize, dataSize, bssSize, entry, codeBase;
    uint64_t imageBase;
    uint32_t sectionAlign, fileAlign;
    uint16_t osMajor, osMinor, imgMajor, imgMinor, subMajor, subMinor;
    uint32_t win32Version, imageSize, headerSize, checksum;
    uint16_t subsystem, dllFlags;
    uint64_t stackReserve, stackCommit, heapReserve, heapCommit;
    uint32_t loaderFlags, dirCount;
    DataDir  dir[16];
};
struct [[gnu::packed]] SectionHeader {
    char     name[8];
    uint32_t virtualSize, rva, rawSize, rawOffset, relocs, lines;
    uint16_t relocCount, lineCount;
    uint32_t flags;
};
struct [[gnu::packed]] ImportDesc { uint32_t lookup, timestamp, forwarder, name, iat; };
struct [[gnu::packed]] ExportDir {
    uint32_t flags, timestamp;
    uint16_t major, minor;
    uint32_t name, ordinalBase, functionCount, nameCount, functions, names, ordinals;
};

constexpr uint32_t DIR_EXPORT = 0, DIR_IMPORT = 1, DIR_RELOC = 5;
constexpr uint32_t SCN_EXEC = 0x20000000, SCN_WRITE = 0x80000000;
constexpr uint32_t MAX_IMAGE = 64 * 1024 * 1024;

struct Loader {
    Process*    p;
    const char* exeDir;
    char        error[192];

    int fail(const char* a, const char* b = "", const char* c = "", const char* d = "") {
        str_copy(error, a, sizeof(error));
        str_cat(error, b, sizeof(error));
        str_cat(error, c, sizeof(error));
        str_cat(error, d, sizeof(error));
        return -1;
    }
};

const OptionalHeader64* opt_header(const Module& m) {
    uint32_t pe = *reinterpret_cast<const uint32_t*>(m.image + 0x3C);
    return reinterpret_cast<const OptionalHeader64*>(m.image + pe + 4 + sizeof(FileHeader));
}

DataDir data_dir(const Module& m, uint32_t i) {
    const auto* o = opt_header(m);
    if (i >= o->dirCount || i >= 16) return { 0, 0 };
    DataDir d = o->dir[i];
    if (d.rva >= m.size || d.size > m.size - d.rva) return { 0, 0 };
    return d;
}

// Bounds-checked access to a loaded image.
template <typename T>
T* at(const Module& m, uint64_t rva, size_t count = 1) {
    if (rva >= m.size || count * sizeof(T) > m.size - rva) return nullptr;
    return reinterpret_cast<T*>(m.image + rva);
}
const char* str_at(const Module& m, uint64_t rva) {
    for (uint64_t i = rva; i < m.size; ++i) if (!m.image[i]) return reinterpret_cast<const char*>(m.image + rva);
    return nullptr;
}

uint64_t find_export(const Module& m, const char* name, uint32_t ordinal) {
    DataDir d = data_dir(m, DIR_EXPORT);
    const auto* e = d.size ? at<ExportDir>(m, d.rva) : nullptr;
    if (!e) return 0;
    const auto* funcs = at<uint32_t>(m, e->functions, e->functionCount);
    if (!funcs) return 0;
    uint32_t index = ordinal - e->ordinalBase;
    if (name) {
        const auto* names = at<uint32_t>(m, e->names, e->nameCount);
        const auto* ords = at<uint16_t>(m, e->ordinals, e->nameCount);
        if (!names || !ords) return 0;
        uint32_t lo = 0, hi = e->nameCount; // the PE format requires sorted names
        index = 0xFFFFFFFF;
        while (lo < hi) {
            uint32_t mid = (lo + hi) / 2;
            const char* s = str_at(m, names[mid]);
            if (!s) return 0;
            size_t i = 0;
            while (s[i] && s[i] == name[i]) ++i;
            int cmp = static_cast<uint8_t>(name[i]) - static_cast<uint8_t>(s[i]);
            if (cmp == 0) { index = ords[mid]; break; }
            if (cmp < 0) hi = mid; else lo = mid + 1;
        }
    }
    if (index >= e->functionCount || !funcs[index]) return 0;
    uint32_t rva = funcs[index];
    if (rva >= d.rva && rva < d.rva + d.size) return 0; // forwarders are not supported
    return m.base + rva;
}

bool range_unmapped(Process* p, uint64_t base, uint32_t size) {
    if ((base & 0xFFFF) || base < USER_SPACE_START || base + size > USER_SPACE_END) return false;
    uint64_t stackLow = USER_STACK_TOP - USER_STACK_SIZE - 0x10000;
    if (base < PROCINFO_VA + 0x10000 && base + size > stackLow) return false;
    for (uint64_t v = base; v < base + size; v += 4096) if (vmm_user_pte(p->space, v)) return false;
    return true;
}

Module* find_module(Process* p, const char* name) {
    for (uint32_t i = 0; i < p->moduleCount; ++i) if (str_ieq(p->modules[i].name, name)) return &p->modules[i];
    return nullptr;
}

Module* load_dll(Loader& L, const char* name, int depth);

// Maps an image, applies relocations, binds imports and sets page protections.
Module* map_image(Loader& L, const char* name, const uint8_t* file, size_t size, int depth) {
    Process* p = L.p;
    auto bad = [&](const char* why) -> Module* { L.fail(name, ": ", why); return nullptr; };
    if (p->moduleCount == MAX_MODULES) return bad("too many modules");
    if (size < 0x40 || file[0] != 'M' || file[1] != 'Z') return bad("not a Windows program");
    uint32_t pe = *reinterpret_cast<const uint32_t*>(file + 0x3C);
    if (pe > size || size - pe < 4 + sizeof(FileHeader) + sizeof(OptionalHeader64)) return bad("the PE header is damaged");
    if (memcmp(file + pe, "PE\0\0", 4) != 0) return bad("not a Windows program");
    const auto* fh = reinterpret_cast<const FileHeader*>(file + pe + 4);
    const auto* opt = reinterpret_cast<const OptionalHeader64*>(fh + 1);
    if (fh->machine != 0x8664 || opt->magic != 0x20B) return bad("only 64-bit x86 programs can run here");
    size_t secOff = pe + 4 + sizeof(FileHeader) + fh->optionalSize;
    if (secOff > size || (size - secOff) / sizeof(SectionHeader) < fh->sections) return bad("the section table is damaged");
    const auto* secs = reinterpret_cast<const SectionHeader*>(file + secOff);
    uint32_t imageSize = (opt->imageSize + 4095) & ~4095U;
    if (imageSize == 0 || imageSize > MAX_IMAGE || opt->sectionAlign < 4096) return bad("unsupported image layout");
    if (opt->headerSize > size || opt->headerSize > imageSize || pe + 4 + sizeof(FileHeader) + sizeof(OptionalHeader64) > opt->headerSize) {
        return bad("the PE header is damaged");
    }
    for (uint16_t i = 0; i < fh->sections; ++i) {
        uint32_t copy = secs[i].rawSize;
        if (secs[i].virtualSize && copy > secs[i].virtualSize) copy = secs[i].virtualSize;
        if ((secs[i].rva & 4095) || secs[i].rva > imageSize || copy > imageSize - secs[i].rva ||
            secs[i].rawOffset > size || copy > size - secs[i].rawOffset) return bad("a section lies outside the file");
    }

    uint64_t base = opt->imageBase;
    if (!range_unmapped(p, base, imageSize)) {
        base = p->nextDllBase;
        while (!range_unmapped(p, base, imageSize)) base += 0x100000;
        p->nextDllBase = base + ((imageSize + 0x1FFFFULL) & ~0xFFFFULL);
    }

    size_t pages = imageSize / 4096;
    auto* image = static_cast<uint8_t*>(pmm_alloc_pages(pages));
    if (!image) return bad("not enough memory");
    memset(image, 0, imageSize);
    memcpy(image, file, opt->headerSize);
    for (uint16_t i = 0; i < fh->sections; ++i) {
        uint32_t copy = secs[i].rawSize;
        if (secs[i].virtualSize && copy > secs[i].virtualSize) copy = secs[i].virtualSize;
        memcpy(image + secs[i].rva, file + secs[i].rawOffset, copy);
    }

    // Hand the frames to the address space first; from here on they are freed with it.
    for (size_t i = 0; i < pages; ++i) {
        uint32_t flags = 0;
        for (uint16_t s = 0; s < fh->sections; ++s) {
            uint32_t span = secs[s].virtualSize > secs[s].rawSize ? secs[s].virtualSize : secs[s].rawSize;
            if (i * 4096 + 4095 >= secs[s].rva && i * 4096 < static_cast<uint64_t>(secs[s].rva) + span) flags |= secs[s].flags;
        }
        if (!vmm_map_user_page(p->space, base + i * 4096, reinterpret_cast<uint64_t>(image) + i * 4096,
                               flags & SCN_WRITE, flags & SCN_EXEC)) {
            pmm_free_pages(image + i * 4096, pages - i);
            return bad("not enough memory");
        }
    }

    uint32_t index = p->moduleCount++;
    Module& m = p->modules[index];
    str_copy(m.name, name, sizeof(m.name));
    m.base = base;
    m.size = imageSize;
    m.entryRva = opt->entry < imageSize ? opt->entry : 0;
    m.image = image;

    uint64_t delta = base - opt->imageBase;
    if (delta) {
        DataDir d = data_dir(m, DIR_RELOC);
        if (!d.size) return bad("cannot be moved from its preferred address, which is not available");
        for (uint32_t off = 0; off + 8 <= d.size;) {
            const auto* block = at<uint32_t>(m, d.rva + off, 2);
            if (!block || block[1] < 8 || block[1] > d.size - off) return bad("the relocation table is damaged");
            uint32_t pageRva = block[0], count = (block[1] - 8) / 2;
            const auto* ents = reinterpret_cast<const uint16_t*>(block + 2);
            for (uint32_t i = 0; i < count; ++i) {
                uint32_t type = ents[i] >> 12;
                if (type == 0) continue;
                auto* slot = type == 10 ? at<uint64_t>(m, static_cast<uint64_t>(pageRva) + (ents[i] & 0xFFF)) : nullptr;
                if (!slot) return bad("the relocation table is damaged");
                *slot += delta;
            }
            off += block[1];
        }
    }

    DataDir imp = data_dir(m, DIR_IMPORT);
    for (uint64_t rva = imp.rva; imp.size; rva += sizeof(ImportDesc)) {
        const auto* d = at<ImportDesc>(m, rva);
        if (!d) return bad("the import table is damaged");
        if (!d->name || !d->iat) break;
        const char* dllName = str_at(m, d->name);
        if (!dllName) return bad("the import table is damaged");
        Module* dll = load_dll(L, dllName, depth + 1);
        if (!dll) return nullptr;
        for (uint64_t k = 0;; k += 8) {
            const auto* look = at<uint64_t>(m, (d->lookup ? d->lookup : d->iat) + k);
            auto* slot = at<uint64_t>(m, d->iat + k);
            if (!look || !slot) return bad("the import table is damaged");
            uint64_t want = *look;
            if (!want) break;
            const char* fn = nullptr;
            char ordText[16] = "#";
            uint64_t addr;
            if (want >> 63) {
                fmt_u64(ordText + 1, want & 0xFFFF);
                addr = find_export(*dll, nullptr, static_cast<uint32_t>(want & 0xFFFF));
            } else {
                fn = str_at(m, (want & 0x7FFFFFFF) + 2);
                if (!fn) return bad("the import table is damaged");
                addr = find_export(*dll, fn, 0);
            }
            if (!addr) {
                L.fail(name, " needs a function this system does not have yet: ", dllName, "!");
                str_cat(L.error, fn ? fn : ordText, sizeof(L.error));
                return nullptr;
            }
            *slot = addr;
        }
    }

    p->initOrder[p->initCount++] = index; // dependencies come before their users
    return &m;
}

Module* load_dll(Loader& L, const char* name, int depth) {
    char file[32];
    str_copy(file, name, sizeof(file));
    if (!str_iends(file, ".dll")) str_cat(file, ".dll", sizeof(file));
    if (Module* m = find_module(L.p, file)) return m;
    if (depth > 8) { L.fail(name, ": DLLs are nested too deeply"); return nullptr; }
    const char* dirs[] = { L.exeDir, "C:\\Windows\\System32" };
    for (const char* dir : dirs) {
        char path[VFS_MAX_PATH];
        uint8_t* data;
        size_t size;
        if (vfs_normalize(dir, file, path) || vfs_read_file(path, data, size)) continue;
        Module* m = map_image(L, file, data, size, depth);
        kfree(data);
        return m;
    }
    L.fail("The DLL ", file, " was not found.");
    return nullptr;
}

void publish_modules(Process* p) {
    ProcInfo* info = p->info;
    info->moduleCount = p->initCount;
    uint32_t n = 0;
    auto put = [&](const Module& m) {
        ModuleInfo& mi = info->modules[n++];
        mi.base = m.base;
        mi.entry = m.entryRva ? m.base + m.entryRva : 0;
        str_copy(mi.name, m.name, sizeof(mi.name));
    };
    put(p->modules[0]);
    for (uint32_t i = 0; i < p->initCount; ++i) if (p->initOrder[i] != 0) put(p->modules[p->initOrder[i]]);
}

void* map_fresh_page(Process* p, uint64_t va, bool writable) {
    void* page = pmm_alloc_page();
    if (!page) return nullptr;
    memset(page, 0, 4096);
    if (!vmm_map_user_page(p->space, va, reinterpret_cast<uint64_t>(page), writable, false)) {
        pmm_free_page(page);
        return nullptr;
    }
    return page;
}

bool setup_info_pages(Process* p) {
    static_assert(sizeof(ProcInfo) <= 4096);
    auto* teb = static_cast<uint64_t*>(map_fresh_page(p, TEB_VA, true));
    auto* peb = static_cast<uint64_t*>(map_fresh_page(p, PEB_VA, true));
    p->info = static_cast<ProcInfo*>(map_fresh_page(p, PROCINFO_VA, false));
    if (!teb || !peb || !p->info) return false;
    // The documented fields programs and C runtimes read through GS.
    teb[0x08 / 8] = USER_STACK_TOP;
    teb[0x10 / 8] = USER_STACK_TOP - USER_STACK_SIZE;
    teb[0x30 / 8] = TEB_VA;
    teb[0x60 / 8] = PEB_VA;
    return true;
}

bool locate(const char* token, const char* cwd, char out[VFS_MAX_PATH]) {
    bool hasPath = false;
    for (const char* s = token; *s; ++s) hasPath = hasPath || *s == '\\' || *s == '/' || *s == ':';
    const char* dirs[] = { cwd, "C:\\Programs", "C:\\Windows\\System32", "D:\\" };
    char withExe[VFS_MAX_PATH];
    str_copy(withExe, token, sizeof(withExe));
    str_cat(withExe, ".exe", sizeof(withExe));
    DirEntry e;
    for (const char* dir : dirs) {
        const char* names[] = { withExe, token };
        for (const char* n : names) {
            if (n == token && !str_iends(token, ".exe")) continue; // only .exe files are programs
            if (vfs_normalize(dir, n, out) == ST_OK && vfs_stat(out, e) == ST_OK && !e.isDirectory) return true;
        }
        if (hasPath) break;
    }
    return false;
}

} // namespace

namespace BriansKernel {

uint64_t process_load_dll(Process* p, const char* name) {
    Loader L{ p, p->cwd, {} };
    uint32_t before = p->moduleCount;
    Module* m = load_dll(L, name, 0);
    if (!m) {
        // A half-bound module must never look loaded to a later request.
        for (uint32_t i = before; i < p->moduleCount; ++i) p->modules[i].name[0] = '\0';
        return 0;
    }
    publish_modules(p);
    return m->base;
}

uint32_t process_spawn(const char* cmd, const char* cwd, bool detached, bool quiet, bool* found) {
    while (*cmd == ' ') ++cmd;
    char token[VFS_MAX_PATH];
    size_t n = 0;
    bool quoted = *cmd == '"';
    for (const char* s = cmd + (quoted ? 1 : 0); *s && (quoted ? *s != '"' : *s != ' ') && n + 1 < sizeof(token); ++s) token[n++] = *s;
    token[n] = '\0';

    char path[VFS_MAX_PATH];
    bool ok = n > 0 && locate(token, cwd, path);
    if (found) *found = ok;
    if (!ok) {
        if (!quiet) { console_print("Program not found: "); console_print(token); console_print("\n"); }
        return 0;
    }

    uint8_t* data = nullptr;
    size_t size = 0;
    if (int st = vfs_read_file(path, data, size)) {
        console_print(vfs_status_text(st));
        console_print("\n");
        return 0;
    }

    char dir[VFS_MAX_PATH];
    str_copy(dir, path, sizeof(dir));
    size_t slash = str_len(dir);
    while (slash > 3 && dir[slash - 1] != '\\') --slash;
    char base[32];
    str_copy(base, dir + slash, sizeof(base));
    dir[slash > 3 ? slash - 1 : 3] = '\0';

    auto* p = static_cast<Process*>(kmalloc(sizeof(Process)));
    if (p) {
        memset(p, 0, sizeof(*p));
        p->space = vmm_create_process_space();
        p->nextDllBase = USER_DLL_BASE;
        p->nextVmBase = USER_VM_BASE;
        str_copy(p->cwd, cwd, sizeof(p->cwd));
    }
    Loader L{ p, dir, "Not enough memory." };
    uint32_t pid = 0;
    if (p && p->space && setup_info_pages(p) && map_image(L, base, data, size, 0)) {
        // kernel32 is always present: it owns the code that runs before the entry point.
        Module* k32 = load_dll(L, "kernel32.dll", 1);
        uint64_t start = k32 ? find_export(*k32, "BriansProcessStart", 0) : 0;
        if (k32 && !start) L.fail("kernel32.dll is damaged.");
        if (start && !p->modules[0].entryRva) { L.fail(base, " has no entry point."); start = 0; }
        if (start) {
            publish_modules(p);
            p->info->exeBase = p->modules[0].base;
            p->info->exeEntry = p->modules[0].base + p->modules[0].entryRva;
            str_copy(p->info->exePath, path, sizeof(p->info->exePath));
            str_copy(p->info->cmdLine, cmd, sizeof(p->info->cmdLine));
            // Win64 entry: 32 bytes of home space, then RSP = 8 modulo 16.
            pid = scheduler_spawn_ring3(base, p, start, USER_STACK_TOP - 0x48, detached);
            if (!pid) L.fail("Too many programs are running.");
        }
    }
    kfree(data);
    if (!pid) {
        process_destroy(p);
        console_print(L.error);
        console_print("\n");
    }
    return pid;
}

} // namespace BriansKernel
