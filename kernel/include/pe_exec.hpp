// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stddef.h>
#include <stdint.h>

namespace BriansKernel {

struct Process;

// Starts a program from a Windows-style command line. The program is looked up
// as given, then in cwd, C:\Programs, C:\Windows\System32 and D:\; ".exe" is
// optional. Returns the new PID, or 0 after printing the reason, unless `quiet`
// and the program simply does not exist.
uint32_t process_spawn(const char* commandLine, const char* cwd, bool detached, bool quiet = false, bool* found = nullptr);

// Loads a DLL into a running process and returns its base, or 0.
uint64_t process_load_dll(Process* p, const char* name);

} // namespace BriansKernel
