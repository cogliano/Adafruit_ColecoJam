// cart_reader.h -- ColecoVision cartridge reader shield
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
// For ENABLE_MEGACART, used below.
#include "config.h"
#include <stdbool.h>

// True when a cartridge is seated and its header signature checks out.
bool cart_present(void);

// Reads the cartridge into `dst`. Returns the number of bytes read, which will
// be a multiple of 8 KB (8/16/24/32 KB depending on how many ROM banks the
// cartridge populates). Returns 0 on failure.
uint32_t cart_read(uint8_t *dst, uint32_t max_len);

// The first two bytes seen through each of the four chip selects during the
// last cart_present() call: [cs0 b0, cs0 b1, cs1 b0, cs1 b1, ...]. Returns how
// many bytes were copied. A cartridge should start AA 55 or 55 AA.
int cart_probe_bytes(uint8_t *dst, int max);

// Which chip select carried that header, or -1 if none did. A value other
// than 0 means the chip select ordering differs from the assumed one.
int cart_header_bank(void);

// Diagnostics from the last cart_read(): the size before and after trimming,
// and one character per chip select (P populated, B blank but real, U floating
// so skipped, '-' not reached).
struct CartReadStatus {
    uint32_t raw;
    uint32_t trimmed;
    char     banks[5];
    uint8_t  uniform_value;   // the repeated byte, when a bank looked uniform
    uint8_t  detect_tries;    // bank-detection passes used, 0 if not attempted
    char     detect_why;      // why the last pass ended: E empty window,
                              // U bank 1 matched bank 0, B a count matched,
                              // X something switched but no count wrapped
};
extern CartReadStatus cart_status;

#if ENABLE_MEGACART
// Progress callback for a long dump: called with bytes done and the total.
typedef void (*cart_progress_fn)(uint32_t done, uint32_t total);

// Dump a bank-switched cartridge into `dst`, which must be large enough for
// the whole ROM -- in practice the PSRAM buffer. Returns the number of bytes
// read, or 0 if the cartridge is not bank-switched (use cart_read() for that).
//
// The banking is on the cartridge, so this drives the bank select itself,
// discovers how many banks there are, and reads each one.
uint32_t cart_read_banked(uint8_t *dst, uint32_t max_len, cart_progress_fn progress);

// Fills out16 with one byte from the start of the switchable window for each
// of the first 16 banks, selecting each bank first. Sixteen identical bytes
// mean selecting a bank changes nothing.
void cart_bank_probe(uint8_t *out16);

// Reads 0xFFF0-0xFFFF into out16, and fills hist5 with 'Y'/'N' per register
// address for whether its value followed the bus's recent history. Reads only,
// safe on any cartridge. Evidence, not a verdict: see the definition for why
// the test can only prove a bus floating, never prove it driven.
void cart_probe_register_bus(uint8_t *out16, char *hist5);

// How the last read selected banks: 'W' by writing 0xFFFF, 'R' by reading
// 0xFFC0+n.
char cart_sel_char(void);

#if CART_ALLOW_DATA_WRITE
// Which data lines reach the bank register. bits9 gets 'X'/'.' per line, D0
// first; *distinct gets how many different banks values 0-15 produce.
void cart_bank_bit_walk(char *bits9, int *distinct);

// Fingerprint the 0xC000 window for each bank value 0-7, twice. fp8 gets the
// first sweep, fp8b the second; values that differ between them are unstable
// rather than switched.
// Is the 0xC000 window stable at all? *quiet is how many distinct
// fingerprints eight sweeps give with nothing written; *same is the same with
// one identical value written before each sweep. quiet > 1 means the read path
// is unreliable and no write experiment can be read. Reads only for *quiet.
void cart_read_stability(int *quiet, int *same);

#if CART_ALLOW_DATA_WRITE
// Which data lines reach the bank register, four trials each. out9 gets 'X'
// (reached every time), '.' (never) or '?' (inconsistent) per line, D0 first.
void cart_line_walk(char *out9);
#endif

#if CART_ALLOW_DATA_WRITE
// Distinct fingerprints banks 0-7 produce for: the plain bank value written to
// 0xFFFC, 0xFFFD, 0xFFFE, 0xFFFF, then (bank<<1)|1 written to 0xFFFF. An 8
// means that combination switches banks; all ones means writes do nothing.
void cart_encoding_probe(int *out5);
#endif

#if CART_ALLOW_DATA_WRITE
// Repeatability of an identical write against data hold time. *us5 points at
// the five hold times tried; out5 gets how many distinct outcomes eight
// identical writes produced at each. A 1 means that timing is reliable.
void cart_write_timing_sweep(const uint32_t **us5, int *out5);
#endif

// fp8/fp8b are two sweeps of the 0xC000 window for banks 0-7; fp8w3 is the
// 0xE000 window for the same banks, which says whether banks are 8 or 16 KB.
void cart_bank_fingerprints(uint16_t *fp8, uint16_t *fp8b, uint16_t *fp8w3);
#endif

#if CART_ALLOW_DATA_WRITE
// Drive a bank number into one of the four registers. See CART_ALLOW_DATA_WRITE
// in config.h before enabling: there are no series resistors on the data lines.
void cart_ocm_write_bank(int reg, uint8_t bank);

// Which register moves which window. Fills out17 with 16 characters, '.' or
// 'X', register-major: index r*4+w says whether window w moved when register r
// changed. All dots means no write reached the cartridge at all.
void cart_ocm_map_probe(char *out17);
#endif
#endif
