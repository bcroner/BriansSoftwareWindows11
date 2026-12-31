#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Brian Croner / Brians Software
"""Boots the ISO in QEMU and drives the command prompt over the serial port.

    tools/build_iso_and_run.sh --no-run && python3 tests/qemu_smoke_test.py [--uefi OVMF_CODE.fd]

Needs qemu-system-x86_64. With MinGW-w64 installed it also runs stock Win32 binaries.
"""
import argparse
import http.server
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import fat32_image  # noqa: E402

ISO = os.path.join(ROOT, "build/BriansSoftwareWindows11.iso")
PROMPT = re.compile(r"[A-Z]:\\[^\r\n>]*> $")
PAYLOAD = bytes((i * 7 + i // 251) & 255 for i in range(300000))
failures = []


class Web(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        body = PAYLOAD if self.path == "/big" else b"hello from http\n"
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *_):
        pass


class Machine:
    def __init__(self, disk, uefi=None, memory="256M", extra=()):
        cmd = ["qemu-system-x86_64", "-cdrom", ISO, "-boot", "d", "-m", memory, "-display", "none", "-no-reboot",
               "-serial", "stdio", "-monitor", "none", "-netdev", "user,id=n0", "-device", "e1000,netdev=n0"]
        if disk:
            cmd += ["-drive", "file=%s,format=raw,index=0,media=disk" % disk]
        if uefi:
            cmd += ["-drive", "if=pflash,format=raw,readonly=on,file=" + uefi]
        self.p = subprocess.Popen(cmd + list(extra), stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.text = ""
        self.lock = threading.Lock()
        threading.Thread(target=self._pump, daemon=True).start()
        self.boot = self._until(0, 180)

    def _pump(self):
        while True:
            b = os.read(self.p.stdout.fileno(), 4096)
            if not b:
                return
            with self.lock:
                self.text += b.decode("latin-1")

    def _until(self, start, timeout):
        end = time.time() + timeout
        while time.time() < end and self.p.poll() is None:
            with self.lock:
                t = self.text[start:]
            if PROMPT.search(t) and len(t) > 6:
                return t.replace("\r", "")
            time.sleep(0.05)
        with self.lock:
            raise RuntimeError("no prompt; last output:\n" + self.text[-1500:])

    def send(self, s):
        for c in s:  # at a typist's pace: the UART has a 16-byte buffer
            self.p.stdin.write(c.encode())
            self.p.stdin.flush()
            time.sleep(0.004)

    def run(self, line, timeout=60):
        with self.lock:
            start = len(self.text)
        self.send(line + "\r")
        time.sleep(0.05)
        return self._until(start + len(line), timeout)

    def close(self):
        self.p.kill()
        self.p.wait()


def check(name, ok, detail=""):
    print("%-6s %s" % ("ok" if ok else "FAILED", name), flush=True)
    if not ok:
        failures.append(name)
        print("       " + detail.strip().replace("\n", "\n       "))


def expect(m, line, *wanted, timeout=60):
    out = m.run(line, timeout)
    check(line, all(w in out for w in wanted), out)
    return out


def free_mib(m):
    return int(re.search(r"Free: +(\d+) MiB", m.run("meminfo"))[1])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--uefi", help="path to an OVMF code image")
    args = ap.parse_args()
    tmp = tempfile.mkdtemp(prefix="brians-")
    disk = os.path.join(tmp, "disk.img")
    fat32_image.create(disk, 64)

    files = []
    mingw = shutil.which("x86_64-w64-mingw32-gcc")
    if mingw:
        for src, name in (("win32_crt_test.c", "CRTTEST.EXE"), ("win32_fault_test.c", "FAULT.EXE")):
            exe = os.path.join(tmp, name)
            subprocess.run([mingw, "-O1", "-w", os.path.join(ROOT, "tests", src), "-o", exe], check=True)
            files.append(exe)
    good = open(os.path.join(ROOT, "build/kernel/isodir/boot/system/hello.exe"), "rb").read()
    rng = random.Random(11)
    for i in range(60):  # damaged programs: header bytes changed, or the file cut short
        b = bytearray(good)
        for _ in range(rng.randint(1, 4)):
            b[rng.randrange(0x40, 0x400)] = rng.choice((0, 1, 0x7F, 0x80, 0xFF, rng.randrange(256)))
        if i % 5 == 0:
            b = b[:rng.randrange(1, len(b))]
        path = os.path.join(tmp, "BAD%d.EXE" % i)
        open(path, "wb").write(b)
        files.append(path)
    with open(disk, "r+b") as f:
        vol = fat32_image.Volume(f)
        for path in files:
            with open(path, "rb") as s:
                vol.put(os.path.basename(path), s.read())
        vol.close()

    web = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Web)
    threading.Thread(target=web.serve_forever, daemon=True).start()
    url = "http://10.0.2.2:%d" % web.server_port

    m = Machine(disk, args.uefi)
    check("boots to the prompt with D: mounted", "D: FAT32" in m.boot, m.boot)
    m.run("hello")
    before = free_mib(m)

    expect(m, "hello", "Hello from a Win32 program in Ring-3!")
    expect(m, "sysinfo", "Running in Ring-3")
    expect(m, "worker", "Checkpoint 3/3", timeout=120)
    expect(m, "nosuchthing", "not a command or program")
    expect(m, "mkdir D:\\SUB")
    expect(m, "echo saved text > D:\\SUB\\A.TXT", "Wrote 11 bytes")
    expect(m, "echo more >> D:\\SUB\\A.TXT", "Wrote 5 bytes")
    expect(m, "type D:\\SUB\\A.TXT", "saved text\nmore")
    expect(m, "del D:\\SUB", "not empty")
    expect(m, "copy D:\\SUB\\A.TXT C:\\Users\\Admin", "Copied to C:\\Users\\Admin\\A.TXT")
    expect(m, "type c:/users/admin/a.txt", "saved text")
    expect(m, "del D:\\SUB\\A.TXT")
    expect(m, "del D:\\SUB")
    expect(m, "type D:\\SUB\\A.TXT", "cannot find the path")
    expect(m, "echo x > D:\\much-too-long.text", "8.3")
    expect(m, "del C:\\Windows\\System32\\kernel32.dll", "Access is denied")

    expect(m, "dhcp", "Connected. 10.0.2.15")
    expect(m, "ping", "Replies received: 4 of 4")
    expect(m, "curl %s/" % url, "HTTP 200", "hello from http")
    expect(m, "curl %s/big > D:\\BIG.BIN" % url, "Wrote 300000 bytes", timeout=120)
    expect(m, "curl https://example.com", "not supported")

    if mingw:
        expect(m, 'D:\\CRTTEST one "two words" q\\"t', "CRT-TEST PASS", timeout=120)
        for case in ("null", "kread", "kwrite", "code", "div", "cli", "int48", "nx", "recurse", "stack"):
            out = m.run("D:\\FAULT " + case, 60)
            check("fault " + case + " stops only the program", "stopped:" in out and "NOT STOPPED" not in out, out)
        expect(m, "D:\\FAULT syscalls", "SYSCALLS SURVIVED", timeout=120)
        with m.lock:
            start = len(m.text)
        m.send("D:\\FAULT loop\r")
        time.sleep(1.5)
        m.send("\x03")
        check("Ctrl+C stops an endless loop", "^C" in m._until(start + 14, 30))
    else:
        print("skip   MinGW programs (x86_64-w64-mingw32-gcc is not installed)")

    for i in range(60):
        with m.lock:
            start = len(m.text)
        m.send("D:\\BAD%d\r" % i)
        try:
            m._until(start + 8, 4)
        except RuntimeError:  # a damaged program may loop: that is its right
            m.send("\x03")
            m._until(start + 8, 30)
    expect(m, "hello", "Hello from a Win32 program")
    check("60 damaged programs did no harm", "KERNEL PANIC" not in m.text)
    for _ in range(40):
        m.run("hello")
    after = free_mib(m)
    check("no memory is lost (%d MiB before, %d MiB after)" % (before, after), before - after <= 2)
    m.close()

    with open(disk, "rb") as f:
        vol = fat32_image.Volume(f)
        block = b"".join(vol.read(vol.lba(c), vol.spc) for c in vol.chain(vol.root))
        entry = next((block[o:o + 32] for o in range(0, len(block), 32) if block[o:o + 11] == b"BIG     BIN"), None)
        data = b""
        if entry:
            for c in vol.chain(entry[21] << 24 | entry[20] << 16 | entry[27] << 8 | entry[26]):
                data += vol.read(vol.lba(c), vol.spc)
        check("the downloaded file is intact on the host", data[:len(PAYLOAD)] == PAYLOAD)
    if shutil.which("fsck.fat"):
        r = subprocess.run(["fsck.fat", "-n", disk], capture_output=True, text=True)
        check("fsck.fat finds no errors", r.returncode == 0, r.stdout)

    # A disk with unknown contents must never be written to.
    foreign = os.path.join(tmp, "foreign.img")
    original = bytes(rng.randrange(256) for _ in range(4096)) + bytes(40 * 1024 * 1024)
    open(foreign, "wb").write(original)
    m = Machine(foreign, args.uefi)
    check("a foreign disk is recognised", "left untouched" in m.boot, m.boot)
    expect(m, "echo x > D:\\X.TXT", "cannot find the path")
    m.close()
    check("a foreign disk is left untouched", open(foreign, "rb").read() == original)

    blank = os.path.join(tmp, "blank.img")
    with open(blank, "wb") as f:
        f.truncate(48 * 1024 * 1024)
    m = Machine(blank, args.uefi)
    check("a blank disk is not formatted by itself", "disk is blank" in m.boot, m.boot)
    expect(m, "format D:", "ERASES EVERYTHING")
    expect(m, "format D: /yes", "formatted and ready")
    expect(m, "echo kept > D:\\K.TXT", "Wrote 5 bytes")
    m.close()
    m = Machine(blank, args.uefi)
    expect(m, "type D:\\K.TXT", "kept")
    m.send("shutdown\r")
    try:
        m.p.wait(20)
        check("shutdown powers off", True)
    except subprocess.TimeoutExpired:
        check("shutdown powers off", False)
        m.close()
    if shutil.which("fsck.fat"):
        r = subprocess.run(["fsck.fat", "-n", blank], capture_output=True, text=True)
        check("a disk formatted by the system passes fsck.fat", r.returncode == 0, r.stdout)

    shutil.rmtree(tmp)
    print("\n%s" % ("All checks passed." if not failures else "%d FAILED: %s" % (len(failures), ", ".join(failures))))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
