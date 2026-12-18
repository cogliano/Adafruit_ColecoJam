// game_db.h -- ROMs that need a mapper the file itself does not declare
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The CRC32 values and the titles are taken from Gearcoleco's src/game_db.h
// (Copyright (C) 2021 Ignacio Sanchez, GPL-3.0-or-later), which is the same
// licence as this project.
//
// Why a database rather than a signature: an Opcode Super Game Cartridge ROM
// looks exactly like an ordinary ColecoVision ROM from the outside. Its header
// is a normal one, its length is a normal power-of-two, and nothing in the file
// says which mapper the PCB carries. The only way to know is to recognise the
// ROM, which is how every emulator that supports these titles does it.
#pragma once
#include <stdint.h>

// Standard zlib CRC32: reflected polynomial 0xEDB88320, pre- and post-inverted.
// Computed over the ROM file exactly as it is on disk, before any padding,
// because that is what the published CRCs cover.
//
// Four bits at a time, so the table is 16 entries instead of 256. A megabyte
// takes a few milliseconds, which is lost in the time it takes to read the
// file off the SD card.
static inline uint32_t cv_crc32(const uint8_t *buf, uint32_t len) {
    static const uint32_t tab[16] = {
        0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu,
        0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
        0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu,
        0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu,
    };
    uint32_t crc = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < len; i++) {
        crc ^= buf[i];
        crc = (crc >> 4) ^ tab[crc & 0x0F];
        crc = (crc >> 4) ^ tab[crc & 0x0F];
    }
    return crc ^ 0xFFFFFFFFu;
}

// Flags a ROM can carry in the table below.
#define GDB_OCM     0x01    // Opcode Super Game Cartridge mapper
#define GDB_F18A    0x02    // needs an F18A video chip, which is not emulated

struct CvGameDbEntry {
    uint32_t    crc;
    const char *title;
    uint8_t     flags;
};

// Opcode titles that use the Super Game Cartridge mapper.
//
// The ones marked GDB_F18A also need an F18A, a replacement video chip with
// its own GPU. That is not emulated here, so those will not run even with the
// mapper in place -- they are listed so the loader can say why rather than
// showing a blank screen.
static const CvGameDbEntry cv_game_db[] = {
    { 0xE4676D56u, "Amidar (Opcode)",            GDB_OCM | GDB_F18A },
    { 0x76004C98u, "DK Arcade (Opcode)",         GDB_OCM | GDB_F18A },
    { 0xC4EA9601u, "DK Jr. Arcade (Opcode)",     GDB_OCM            },
    { 0x6C8113C1u, "Goonies (Opcode)",           GDB_OCM | GDB_F18A },
    { 0x30D337E4u, "Gradius (Opcode)",           GDB_OCM            },
    { 0x2426C300u, "Gradius (Opcode) Alt",       GDB_OCM            },
    { 0x80586CC5u, "Knightmare (Opcode)",        GDB_OCM | GDB_F18A },
    { 0xBDAE4248u, "Moon Cresta (Opcode)",       GDB_OCM | GDB_F18A },
    { 0xDE785EE3u, "Pacman DX (Opcode)",         GDB_OCM            },
    { 0x6831AD48u, "Penguin Adventure (Opcode)", GDB_OCM            },
    { 0xCF803DDCu, "Time Pilot (Opcode)",        GDB_OCM            },
};

#define CV_GAME_DB_COUNT  (sizeof(cv_game_db) / sizeof(cv_game_db[0]))

// The entry for a ROM, or nullptr when it is not a known special case.
static inline const CvGameDbEntry *cv_game_db_find(uint32_t crc) {
    for (unsigned i = 0; i < CV_GAME_DB_COUNT; i++)
        if (cv_game_db[i].crc == crc) return &cv_game_db[i];
    return nullptr;
}
