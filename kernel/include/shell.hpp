// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once

namespace BriansKernel {

[[noreturn]] void shell_task(); // the command prompt in the Terminal window
bool shell_is_idle();           // true while it waits for a command

} // namespace BriansKernel
