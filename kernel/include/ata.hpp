// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stdint.h>
#include <stddef.h>

namespace BriansKernel {

bool ata_init();
bool ata_is_present();
bool ata_read_sector(uint32_t lba, uint8_t* out512);
bool ata_write_sector(uint32_t lba, const uint8_t* in512);

// Persist/restore a named file onto LBA 1..N of the primary ATA disk
bool ata_save_named_file(const char* name, const uint8_t* data, uint32_t size);
bool ata_load_named_file(char* outName, size_t maxName, uint8_t* outBuf, uint32_t maxBuf, uint32_t* outSize);

} // namespace BriansKernel
