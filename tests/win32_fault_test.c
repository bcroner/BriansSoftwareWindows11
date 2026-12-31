/* SPDX-License-Identifier: AGPL-3.0-or-later
   Copyright (C) 2026 Brian Croner / Brians Software

   Misbehaves on request. Each case must end this program and nothing else. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    const char *k = argc > 1 ? argv[1] : "";
    if (!strcmp(k, "null")) *(volatile int *)0 = 1;
    if (!strcmp(k, "kread")) return *(volatile int *)0x101000;
    if (!strcmp(k, "kwrite")) *(volatile int *)0x101000 = 1;
    if (!strcmp(k, "code")) *(volatile char *)(intptr_t)main = 0;
    if (!strcmp(k, "div")) __asm__ volatile("xor %%ecx, %%ecx; div %%ecx" ::: "eax", "ecx", "edx");
    if (!strcmp(k, "cli")) __asm__ volatile("cli");
    if (!strcmp(k, "int48")) __asm__ volatile("int $48");
    if (!strcmp(k, "nx")) { static char ret[] = { (char)0xC3 }; ((void (*)(void))ret)(); }
    if (!strcmp(k, "recurse")) return main(argc, argv) + 1;
    if (!strcmp(k, "stack")) __asm__ volatile("mov $0x101000, %%rsp; push %%rax" ::: "memory");
    if (!strcmp(k, "loop")) for (;;) {}
    if (!strcmp(k, "syscalls")) {
        /* Every system call with every kind of bad pointer. */
        static const uint64_t bad[] = { 0, 0x101000, 0xFFFF800000000000ull, 0x7FFFFFFFFFull, ~0ull };
        for (uint64_t n = 0; n < 64; n++) {
            if (n == 0 || n == 2 || n == 4) continue; /* exit, console read and sleep would stop the loop */
            for (int i = 0; i < 125; i++) {
                uint64_t rax = n;
                register uint64_t r10 __asm__("r10") = bad[i % 5];
                register uint64_t r8 __asm__("r8") = bad[i / 5 % 5];
                __asm__ volatile("syscall" : "+a"(rax) : "D"(bad[i % 5]), "S"(bad[i / 5 % 5]), "d"(bad[i / 25]), "r"(r10), "r"(r8) : "rcx", "r11", "memory");
            }
        }
        printf("SYSCALLS SURVIVED\n");
        return 0;
    }
    printf("NOT STOPPED\n");
    return 0;
}
