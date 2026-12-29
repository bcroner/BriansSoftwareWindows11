// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stdint.h>
#include <stddef.h>

namespace BriansKernel {

bool fat32_mount_or_format();
void fat32_list_root();
bool fat32_write_file_83(const char* name83, const uint8_t* data, uint32_t size);
bool fat32_read_file_83(const char* name83, uint8_t* outBuf, uint32_t maxBuf, uint32_t* outSize);
bool fat32_exec_file_83(const char* name83);

} // namespace BriansKernel
