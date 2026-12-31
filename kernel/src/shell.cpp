// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "shell.hpp"
#include "fat32.hpp"
#include "kutil.hpp"
#include "net.hpp"
#include "pe_exec.hpp"
#include "pmm.hpp"
#include "power.hpp"
#include "rtc.hpp"
#include "scheduler.hpp"
#include "terminal.hpp"
#include "vfs.hpp"

using namespace BriansAbi;

namespace {

using namespace BriansKernel;

char g_cwd[VFS_MAX_PATH] = "C:\\";
bool g_idle = false;

void report(int st) {
    if (st == ST_OK) return;
    console_print(vfs_status_text(st));
    console_putchar('\n');
}

// Takes the next argument, honouring quotes. Returns false when there is none.
bool next_arg(const char*& s, char* out, size_t cap) {
    while (*s == ' ') ++s;
    if (!*s) return false;
    bool quoted = *s == '"';
    if (quoted) ++s;
    size_t n = 0;
    while (*s && (quoted ? *s != '"' : *s != ' ')) {
        if (n + 1 < cap) out[n++] = *s;
        ++s;
    }
    if (quoted && *s) ++s;
    out[n] = '\0';
    return true;
}

bool path_arg(const char*& s, char out[VFS_MAX_PATH]) {
    char raw[VFS_MAX_PATH];
    if (!next_arg(s, raw, sizeof(raw))) {
        console_print("A file or folder name is required.\n");
        return false;
    }
    int st = vfs_normalize(g_cwd, raw, out);
    report(st);
    return st == ST_OK;
}

void cmd_help(const char*) {
    console_print(
        "Files     dir cd type copy del mkdir echo TEXT > FILE   (C: is RAM, D: is the disk)\n"
        "Programs  NAME [ARGS]   start NAME   ps   kill PID\n"
        "Included  hello notepad calc sysinfo worker guiapp netfetch\n"
        "Network   netinfo dhcp ping nslookup curl URL [> FILE]\n"
        "System    ver sysinfo meminfo date vol format cls reboot shutdown\n"
        "Keys      Up/Down history, PgUp/PgDn scroll, Ctrl+C stop, Alt+Tab, Alt+F4\n");
}

void cmd_ver(const char*) { console_print("BriansSoftwareWindows11 Pro [Version 0.2.0-AGPLv3]\n"); }

void cmd_meminfo(const char*) {
    MemoryStats st = pmm_get_stats();
    console_print("RAM total: ");
    console_print_u64(st.totalBytes >> 20);
    console_print(" MiB | Free: ");
    console_print_u64(st.freeBytes >> 20);
    console_print(" MiB | Kernel heap: ");
    console_print_u64(st.heapAllocatedBytes >> 10);
    console_print(" of ");
    console_print_u64(st.heapReservedBytes >> 10);
    console_print(" KiB\n");
}

void cmd_date(const char*) {
    static constexpr const char* DAYS[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    WallClock t = rtc_now();
    console_print(DAYS[t.weekday % 7]);
    console_putchar(' ');
    console_print_u64(t.year);
    console_putchar('-');
    console_print_u64(t.month, 2, '0');
    console_putchar('-');
    console_print_u64(t.day, 2, '0');
    console_putchar(' ');
    console_print_u64(t.hour, 2, '0');
    console_putchar(':');
    console_print_u64(t.minute, 2, '0');
    console_putchar(':');
    console_print_u64(t.second, 2, '0');
    console_print(" (hardware clock)\n");
}

void cmd_ps(const char*) {
    console_print("  PID  RING  STATE     CPU ms    MEM KiB  NAME\n");
    TaskInfo t;
    for (size_t i = 0; scheduler_task_info(i, t); ++i) {
        console_print_u64(t.pid, 5);
        console_print(t.user ? "     3  " : "     0  ");
        console_print(t.state);
        for (size_t p = str_len(t.state); p < 8; ++p) console_putchar(' ');
        console_print_u64(t.cpuTicks * 1000 / TIMER_HZ, 8);
        console_print_u64(t.memoryKiB, 11);
        console_print("  ");
        console_print(t.name);
        console_putchar('\n');
    }
    console_print("Context switches: ");
    console_print_u64(scheduler_get_switch_count());
    console_putchar('\n');
}

void cmd_kill(const char* a) {
    char arg[16];
    uint32_t pid;
    if (!next_arg(a, arg, sizeof(arg)) || !parse_u32(arg, pid)) console_print("Usage: kill PID\n");
    else if (task_kill(pid)) console_print("Stopping it.\n");
    else console_print("No running program has that PID.\n");
}

void cmd_dir(const char* a) {
    char path[VFS_MAX_PATH];
    str_copy(path, g_cwd, sizeof(path));
    while (*a == ' ') ++a;
    if (*a && !path_arg(a, path)) return;
    DirEntry e;
    int st = vfs_stat(path, e);
    if (st) { report(st); return; }
    console_print(" ");
    console_print(path);
    console_putchar('\n');
    uint64_t files = 0, bytes = 0;
    auto show = [&](const DirEntry& d) {
        if (d.isDirectory) console_print("     <DIR>");
        else { console_print_u64(d.size, 10); ++files; bytes += d.size; }
        console_print("  ");
        console_print(d.name);
        console_putchar('\n');
    };
    if (!e.isDirectory) { show(e); return; }
    for (size_t i = 0; vfs_list(path, i, e) == ST_OK; ++i) show(e);
    console_print_u64(files, 10);
    console_print(files == 1 ? "  file, " : "  files, ");
    console_print_u64(bytes);
    console_print(" bytes");
    if (path[0] == 'D') {
        uint64_t total, free;
        fat32_usage(total, free);
        console_print(", ");
        console_print_u64(free >> 10);
        console_print(" KiB free");
    }
    console_putchar('\n');
}

void cmd_cd(const char* a) {
    while (*a == ' ') ++a;
    if (!*a) { console_print(g_cwd); console_putchar('\n'); return; }
    char path[VFS_MAX_PATH];
    if (!path_arg(a, path)) return;
    DirEntry e;
    int st = vfs_stat(path, e);
    if (!st && !e.isDirectory) st = ST_PATH_NOT_FOUND;
    if (st) report(st);
    else str_copy(g_cwd, path, sizeof(g_cwd));
}

void cmd_type(const char* a) {
    char path[VFS_MAX_PATH];
    uint8_t* data;
    size_t size;
    if (!path_arg(a, path)) return;
    if (int st = vfs_read_file(path, data, size)) { report(st); return; }
    console_write(reinterpret_cast<const char*>(data), size);
    if (size && data[size - 1] != '\n') console_putchar('\n');
    kfree(data);
}

void cmd_copy(const char* a) {
    char from[VFS_MAX_PATH], to[VFS_MAX_PATH];
    if (!path_arg(a, from) || !path_arg(a, to)) return;
    DirEntry e;
    if (vfs_stat(to, e) == ST_OK && e.isDirectory) { // copying into a folder keeps the name
        const char* name = from + str_len(from);
        while (name > from && name[-1] != '\\') --name;
        char dir[VFS_MAX_PATH];
        str_copy(dir, to, sizeof(dir));
        if (int st = vfs_normalize(dir, name, to)) { report(st); return; }
    }
    if (str_ieq(from, to)) { console_print("The file cannot be copied onto itself.\n"); return; }
    uint8_t* data;
    size_t size;
    int st = vfs_read_file(from, data, size);
    if (!st) {
        st = vfs_write_file(to, data, size);
        kfree(data);
    }
    if (st) report(st);
    else { console_print("Copied to "); console_print(to); console_putchar('\n'); }
}

void cmd_del(const char* a) {
    char path[VFS_MAX_PATH];
    if (path_arg(a, path)) report(vfs_delete(path));
}

void cmd_mkdir(const char* a) {
    char path[VFS_MAX_PATH];
    if (path_arg(a, path)) report(vfs_mkdir(path));
}

// Splits "text > file" at the last '>' and returns the target, or null.
const char* split_redirect(char* line, bool& append) {
    append = false;
    char* gt = nullptr;
    for (char* s = line; *s; ++s) if (*s == '>') gt = s;
    if (!gt) return nullptr;
    const char* target = gt + 1;
    *gt = '\0';
    if (gt > line && gt[-1] == '>') { append = true; *--gt = '\0'; }
    while (gt > line && gt[-1] == ' ') *--gt = '\0';
    return target;
}

void write_or_append(const char* target, const uint8_t* data, size_t size, bool append) {
    char path[VFS_MAX_PATH];
    if (!path_arg(target, path)) return;
    OpenFile* f;
    int st = vfs_open(path, OPEN_WRITE | OPEN_CREATE | (append ? OPEN_APPEND : OPEN_TRUNCATE), f);
    if (!st) {
        long n = vfs_write(f, data, size);
        st = vfs_close(f);
        if (!st && n < 0) st = static_cast<int>(-n);
    }
    if (st) { report(st); return; }
    console_print("Wrote ");
    console_print_u64(size);
    console_print(" bytes to ");
    console_print(path);
    console_putchar('\n');
}

void cmd_echo(const char* a) {
    char text[512];
    str_copy(text, a, sizeof(text) - 1);
    bool append;
    const char* target = split_redirect(text, append);
    char targetName[VFS_MAX_PATH];
    if (target) str_copy(targetName, target, sizeof(targetName));
    str_cat(text, "\n", sizeof(text));
    if (target) write_or_append(targetName, reinterpret_cast<const uint8_t*>(text), str_len(text), append);
    else console_print(text);
}

void cmd_curl(const char* a) {
    char line[512];
    str_copy(line, a, sizeof(line));
    bool append;
    const char* target = split_redirect(line, append);
    const char* s = line;
    char url[400];
    if (!next_arg(s, url, sizeof(url))) { console_print("Usage: curl http://HOST[:PORT]/PATH [> FILE]\n"); return; }
    constexpr size_t CAP = 4 * 1024 * 1024;
    auto* buf = static_cast<uint8_t*>(kmalloc(CAP));
    if (!buf) { report(ST_NO_MEMORY); return; }
    HttpResult r = net_http_get(url, buf, CAP);
    if (!r.ok) { console_print(r.error); console_putchar('\n'); }
    else if (target) write_or_append(target, buf, r.bodyBytes, append);
    else {
        console_print("HTTP ");
        console_print_u64(r.status);
        console_print(", ");
        console_print_u64(r.bodyBytes);
        console_print(r.truncated ? " bytes (cut off)\n" : " bytes\n");
        size_t show = r.bodyBytes < 4000 ? r.bodyBytes : 4000;
        console_write(reinterpret_cast<const char*>(buf), show);
        if (show && buf[show - 1] != '\n') console_putchar('\n');
        if (show < r.bodyBytes) console_print("... use \"> FILE\" to save all of it.\n");
    }
    kfree(buf);
}

void cmd_nslookup(const char* a) {
    char host[256];
    uint8_t ip[4];
    if (!next_arg(a, host, sizeof(host))) { console_print("Usage: nslookup HOST\n"); return; }
    if (!net_dns_lookup(host, ip)) { console_print("The name could not be resolved.\n"); return; }
    console_print(host);
    console_print(" -> ");
    net_print_ip(ip);
    console_putchar('\n');
}

void cmd_ping(const char* a) {
    char host[256];
    net_ping(next_arg(a, host, sizeof(host)) ? host : nullptr);
}

void cmd_vol(const char*) {
    switch (fat32_state()) {
        case Fat32State::NoDisk:  console_print("D: no ATA disk was found.\n"); break;
        case Fat32State::Blank:   console_print("D: the disk is blank. Type: format D: /yes\n"); break;
        case Fat32State::Foreign: console_print("D: the disk holds something other than FAT32. It was left untouched.\n"); break;
        case Fat32State::Mounted: {
            uint64_t total, free;
            fat32_usage(total, free);
            console_print("D: FAT32, ");
            console_print_u64(total >> 20);
            console_print(" MiB, ");
            console_print_u64(free >> 20);
            console_print(" MiB free\n");
        }
    }
}

void cmd_format(const char* a) {
    char drive[8], yes[8];
    if (!next_arg(a, drive, sizeof(drive)) || !str_ieq(drive, "D:") || !next_arg(a, yes, sizeof(yes)) || !str_ieq(yes, "/yes")) {
        console_print("This ERASES EVERYTHING on the first ATA disk. To go ahead, type: format D: /yes\n");
        return;
    }
    console_print(fat32_format() ? "Drive D: is formatted and ready.\n"
                                 : "Formatting failed. The disk may be missing, faulty or smaller than 33 MiB.\n");
}

void launch(const char* cmd, bool background) {
    bool found = false;
    uint32_t pid = process_spawn(cmd, g_cwd, background, true, &found);
    if (!found) {
        console_print("'");
        console_print(cmd);
        console_print("' is not a command or program. Type 'help'.\n");
        return;
    }
    if (!pid) return;
    if (background) {
        console_print("Started PID ");
        console_print_u64(pid);
        console_putchar('\n');
        return;
    }
    terminal_set_foreground(pid);
    uint32_t code = 0;
    task_wait(pid, ~0ULL, &code);
    terminal_set_foreground(0);
    if (code != 0 && code != 0xC000013A) {
        console_print("(exit code ");
        if (code >= 0x80000000U) { // NTSTATUS values are only recognisable in hex
            console_print("0x");
            for (int s = 28; s >= 0; s -= 4) console_putchar("0123456789ABCDEF"[(code >> s) & 15]);
        } else console_print_u64(code);
        console_print(")\n");
    }
}

void cmd_run(const char* a) { while (*a == ' ') ++a; if (*a) launch(a, false); else console_print("Usage: run PROGRAM\n"); }
void cmd_start(const char* a) { while (*a == ' ') ++a; if (*a) launch(a, true); else console_print("Usage: start PROGRAM\n"); }

// The fat32* commands of version 0.1 keep working: they act on drive D:.
void on_disk(void (*cmd)(const char*), const char* a) {
    while (*a == ' ') ++a;
    char line[VFS_MAX_PATH] = "D:\\";
    str_cat(line, a, sizeof(line));
    cmd(line);
}

struct Command { const char* name; void (*run)(const char* args); };
constexpr Command COMMANDS[] = {
    { "help", cmd_help }, { "ver", cmd_ver }, { "meminfo", cmd_meminfo }, { "date", cmd_date }, { "time", cmd_date },
    { "ps", cmd_ps }, { "tasks", cmd_ps }, { "kill", cmd_kill },
    { "dir", cmd_dir }, { "ls", cmd_dir }, { "cd", cmd_cd }, { "type", cmd_type }, { "cat", cmd_type },
    { "copy", cmd_copy }, { "del", cmd_del }, { "rmdir", cmd_del }, { "mkdir", cmd_mkdir }, { "echo", cmd_echo },
    { "vol", cmd_vol }, { "format", cmd_format },
    { "netinfo", [](const char*) { net_print_info(); } }, { "dhcp", [](const char*) { net_dhcp_discover(); } },
    { "ping", cmd_ping }, { "nslookup", cmd_nslookup }, { "curl", cmd_curl },
    { "run", cmd_run }, { "start", cmd_start }, { "cls", [](const char*) { console_clear(); } },
    { "reboot", [](const char*) { system_reboot(); } }, { "shutdown", [](const char*) { system_shutdown(); } },
    { "fat32dir", [](const char*) { cmd_dir("D:\\"); } },
    { "fat32read", [](const char* a) { on_disk(cmd_type, a); } },
    { "fat32run", [](const char* a) { on_disk(cmd_run, a); } },
    { "fat32start", [](const char* a) { on_disk(cmd_start, a); } },
    { "fat32save", [](const char* a) {
        char line[VFS_MAX_PATH + 8];
        str_copy(line, a, sizeof(line));
        str_cat(line, " D:\\", sizeof(line));
        cmd_copy(line);
    } },
};

void execute(char* line) {
    size_t n = str_len(line);
    while (n && (line[n - 1] == '\n' || line[n - 1] == ' ')) line[--n] = '\0';
    while (*line == ' ') ++line;
    if (!*line) return;

    if (line[1] == ':' && !line[2]) { // "D:" switches drive
        char root[4] = { line[0], ':', '\\', '\0' };
        cmd_cd(root);
        return;
    }
    size_t len = 0;
    while (line[len] && line[len] != ' ' && line[len] != '>') ++len;
    for (const Command& c : COMMANDS) {
        if (str_len(c.name) != len) continue;
        size_t i = 0;
        while (i < len && to_lower(line[i]) == c.name[i]) ++i;
        if (i == len) { c.run(line + len + (line[len] == ' ' ? 1 : 0)); return; }
    }
    launch(line, false);
}

} // namespace

namespace BriansKernel {

bool shell_is_idle() { return g_idle; }

void shell_task() {
    console_print("BriansSoftwareWindows11 Pro [Version 0.2.0-AGPLv3]\n"
                  "(c) 2026 Brian Croner / Brians Software (GNU AGPL-3.0-or-later)\n\n");
    cmd_vol(nullptr);
    console_print(net_is_ready() ? "Network: Intel E1000 found. Type 'dhcp' to connect.\n" : "Network: no supported adapter.\n");
    console_print("Type 'help' for commands.\n\n");
    static char line[512];
    for (;;) {
        console_print(g_cwd);
        console_print("> ");
        g_idle = true;
        size_t n = terminal_read_line(line, sizeof(line));
        g_idle = false;
        if (n) execute(line);
    }
}

} // namespace BriansKernel
