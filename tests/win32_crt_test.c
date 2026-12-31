/* SPDX-License-Identifier: AGPL-3.0-or-later
   Copyright (C) 2026 Brian Croner / Brians Software

   An ordinary C program for Windows, built with stock MinGW-w64. The smoke test
   runs it to prove that unmodified Win32 binaries work. Prints PASS or FAIL. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

static __thread int tls_value = 77;
static int by_value(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

int main(int argc, char **argv) {
    char b[128];
    CHECK(argc == 4 && !strcmp(argv[2], "two words") && !strcmp(argv[3], "q\"t"));
    CHECK(tls_value == 77);

    snprintf(b, sizeof b, "%5d|%-5d|%05d|%x|%s|%.3s|%.2f|%g|%e", 42, 42, 42, 255, "s", "abcdef", 2.675, 1e-5, 12345.678);
    CHECK(!strcmp(b, "   42|42   |00042|ff|s|abc|2.67|1e-05|1.234568e+04"));
    CHECK(strtod("1.7976931348623157e308", NULL) == 1.7976931348623157e308);
    CHECK(fabs(pow(2, 0.5) - sqrt(2)) < 1e-15);

    int a[] = { 5, 3, 9, 1 };
    qsort(a, 4, sizeof *a, by_value);
    CHECK(a[0] == 1 && a[3] == 9);

    char *p = malloc(100000);
    memset(p, 7, 100000);
    p = realloc(p, 3000000);
    CHECK(p && p[99999] == 7);
    free(p);

    FILE *f = fopen("D:\\CRT.TXT", "w");
    CHECK(f != NULL);
    if (f) {
        for (int i = 0; i < 1000; i++) fprintf(f, "line %d\n", i);
        CHECK(fclose(f) == 0);
        int n = 0;
        f = fopen("D:\\CRT.TXT", "r");
        while (fgets(b, sizeof b, f)) n++;
        CHECK(n == 1000 && !strcmp(b, "line 999\n"));
        fclose(f);
        CHECK(remove("D:\\CRT.TXT") == 0);
    }
    CHECK(fopen("D:\\NOPE.TXT", "r") == NULL);

    void *v = VirtualAlloc(NULL, 1 << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    CHECK(v != NULL);
    memset(v, 1, 1 << 20);
    CHECK(VirtualFree(v, 0, MEM_RELEASE));
    CHECK(GetProcAddress(LoadLibraryA("user32.dll"), "MessageBoxA") != NULL);

    STARTUPINFOA si = { sizeof si };
    PROCESS_INFORMATION pi;
    char child[] = "hello";
    DWORD code = 1;
    CHECK(CreateProcessA(NULL, child, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi));
    CHECK(WaitForSingleObject(pi.hProcess, 10000) == WAIT_OBJECT_0);
    CHECK(GetExitCodeProcess(pi.hProcess, &code) && code == 0);

    printf(failures ? "CRT-TEST FAIL\n" : "CRT-TEST PASS\n");
    return failures;
}
