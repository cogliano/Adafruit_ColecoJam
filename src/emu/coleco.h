// coleco.h -- ColecoVision system bus, controllers and frame driver
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#include <stdbool.h>

// For ENABLE_SGM and friends. This header guards declarations on them, and an
// undefined macro is 0 to the preprocessor, so without this a translation unit
// that reached here before config.h would silently lose those declarations
// rather than fail. coleco.cpp once compiled its entire SGM implementation
// away exactly that way, and the build said nothing.
#include "config.h"

#define CV_BIOS_SIZE   0x2000        // 8 KB
#define CV_RAM_SIZE    0x0400        // 1 KB, mirrored eight times at 0x6000
#define CV_ROM_MAX     0x8000        // 32 KB standard cartridge window

// Master timing. 10.738635 MHz / 3 = 3.579545 MHz Z80.
// One TMS9918A scanline is 342 VDP dots = 228 Z80 T-states.
#define CV_CYCLES_PER_LINE   228
#define CV_LINES_PER_FRAME   262
#define CV_CYCLES_PER_FRAME  (CV_CYCLES_PER_LINE * CV_LINES_PER_FRAME)

// Logical ColecoVision controller state, one per port. Set by input.cpp.
enum {
    CV_JOY_UP     = 1 << 0,
    CV_JOY_RIGHT  = 1 << 1,
    CV_JOY_DOWN   = 1 << 2,
    CV_JOY_LEFT   = 1 << 3,
    CV_BTN_RIGHT  = 1 << 4,   // right side action button, read with the keypad
    CV_BTN_LEFT   = 1 << 5,   // left side action button, read with the joystick
};

// Keypad key indices. CV_KEY_NONE means nothing held.
enum {
    CV_KEY_0 = 0, CV_KEY_1, CV_KEY_2, CV_KEY_3, CV_KEY_4,
    CV_KEY_5, CV_KEY_6, CV_KEY_7, CV_KEY_8, CV_KEY_9,
    CV_KEY_STAR, CV_KEY_HASH,
    CV_KEY_NONE = 0xFF,
};

struct CVController {
    uint8_t joy;        // bitmask of CV_JOY_* / CV_BTN_*
    uint8_t keypad;     // CV_KEY_* or CV_KEY_NONE
};

extern CVController cv_pad[2];

// NMIs delivered since reset. The vertical blank drives every ColecoVision
// game's main loop, so this advancing at ~60/s is the sign of a healthy
// machine; frozen while the CPU still runs means the game is waiting on an
// interrupt that stopped coming.
extern uint32_t cv_nmi_count;

// Latched interrupt-line state used for edge detection.
bool cv_prev_irq(void);

// Captured when the last NMI was raised: where the CPU was, the status-read
// count at that moment, and the BIOS RAM dispatch hook.
extern uint16_t cv_last_nmi_pc;
extern uint32_t cv_reads_at_nmi;
extern uint16_t cv_nmi_vector;

bool cv_init(const uint8_t *bios, uint32_t bios_len);
void cv_load_rom(const uint8_t *rom, uint32_t len);
void cv_reset(void);

// Runs a single scanline of the machine: CV_CYCLES_PER_LINE of Z80 time plus
// the matching VDP line. `line_dest` receives 256 RGB565 pixels, or may be
// null for lines that are not being displayed.
void cv_run_scanline(uint16_t *line_dest);

// Convenience: run a whole frame into a 256x192 RGB565 buffer with the given
// stride in pixels.
void cv_run_frame(uint16_t *fb, int stride);

// Render `count` mono samples of machine audio: the SN76489 always, with the
// Super Game Module's AY-3-8910 mixed in when a game has used it.
void cv_render_audio(int16_t *buf, int count);

// MegaCart state, for reporting what a cartridge was understood to be.
// cv_rom_banks() is 0 when the ROM is not banked.
uint32_t cv_rom_banks(void);
uint32_t cv_rom_boot_bank(void);

// The bank currently mapped at 0x8000, for diagnosing a MegaCart that starts
// and then loses its way.
uint32_t cv_rom_cur_bank(void);

// True when the loaded cartridge is an Activision PCB, which is the only kind
// that carries an EEPROM. Nothing else has anything to save.
bool cv_rom_has_eeprom(void);

#if ENABLE_OCM
// Opcode Super Game Cartridge mapper. The EEPROM buffer is 1 KB and is
// supplied by the loader, which also saves and restores it.
void cv_ocm_attach(uint8_t *eeprom_1k);
bool cv_rom_is_ocm(void);

// Force the OCM mapper on the next cv_load_rom, for a cartridge dumped off the
// shield whose CRC will not be in any database.
void cv_set_ocm_override(bool on);
void cv_ocm_frame(void);        // call once per frame: expires the read window
bool cv_ocm_dirty(void);        // the game has stored something
void cv_ocm_clear_dirty(void);

// What the game database said, when it recognised the ROM. The title is
// nullptr for anything unrecognised. F18A is a replacement video chip with its
// own GPU, which is not emulated -- a ROM needing one will not run, and saying
// so beats a blank screen.
const char *cv_rom_db_title(void);
bool cv_rom_needs_f18a(void);

// CRC32 of the ROM as loaded, recognised or not. Worth showing: a dump whose
// CRC differs from the published one gets no mapper and fails silently.
uint32_t cv_rom_crc(void);

// CRC32 of the BIOS passed to cv_init. Shown on the menu so the file in use
// can be confirmed -- which matters now that COLECOJAM.BIN overrides
// COLECO.BIN silently.
uint32_t cv_bios_crc(void);
#endif

#if ENABLE_SGM
// Super Game Module state and register-write counts, for the debug overlay.
void cv_sgm_debug(bool *upper, bool *lower,
                  uint32_t *w53, uint32_t *w7f, uint32_t *way);
#endif
