// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stdint.h>

namespace BriansKernel {

bool     ata_init();
bool     ata_is_present();
uint32_t ata_sector_count(); // LBA28 capacity of the primary master
bool     ata_read(uint32_t lba, uint32_t count, void* out);
bool     ata_write(uint32_t lba, uint32_t count, const void* in);
bool     ata_flush(); // forces the drive's write cache to the medium

} // namespace BriansKernel
