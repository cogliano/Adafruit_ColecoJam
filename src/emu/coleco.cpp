// coleco.cpp -- ColecoVision system bus
//
// Memory map
//   0x0000-0x1FFF   BIOS ROM (COLECO.BIN)
//   0x2000-0x5FFF   expansion, reads open bus (0xFF)
//   0x6000-0x7FFF   1 KB RAM, mirrored eight times
//   0x8000-0xFFFF   cartridge ROM
//
// I/O map (only address bits 7..5 are decoded)
//   0x80-0x9F  write  select keypad mode on both controller ports
//   0xA0-0xBF  r/w    VDP: even address = data, odd address = control/status
//   0xC0-0xDF  write  select joystick mode on both controller ports
//   0xE0-0xFF  write  SN76489A
//              read   controller port; address bit 1 picks port 1 or 2
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "coleco.h"
// Needed for ENABLE_SGM. Without it every #if ENABLE_SGM below reads as 0
// and the module quietly compiles away -- no warning, no error, just a
// machine that ignores the SGM ports.
#include "config.h"
#include "z80.h"
#include "tms9918.h"
#include "sn76489.h"
#include "ay8910.h"
#include "eeprom24.h"
#include "game_db.h"
#include <string.h>

#ifdef PICO_ON_DEVICE
#include "pico.h"
#define HOT __not_in_flash_func
#else
#define HOT(x) x
#endif

CVController cv_pad[2];

static const uint8_t *cv_bios = nullptr;
static const uint8_t *cv_rom  = nullptr;
static uint32_t       cv_rom_len = 0;
static uint8_t        cv_ram[CV_RAM_SIZE];

#if ENABLE_MEGACART
// MegaCart banking.
//
//   0x8000-0xBFFF   the LAST bank of the ROM, always fixed
//   0xC000-0xFFFF   a switchable 16 KB bank
//
// Note which way round that is. The FIXED half is the lower one, and it holds
// the last bank of the ROM -- which is why a MegaCart carries its AA 55 header
// at the start of its last bank, since that is what the BIOS sees at 0x8000.
//
// The bank is selected by READING from 0xFFC0 + n, not by writing anywhere.
// Those addresses sit inside the switchable window itself, so an ordinary
// instruction fetch there switches banks as a side effect. That is how the
// hardware works and games rely on it.
//
// cv_bank_mask is 0 for a plain cartridge, which switches all of this off.
static uint32_t       cv_bank_mask  = 0;        // banks - 1
static const uint8_t *cv_bank_ptr   = nullptr;  // what 0x8000 currently sees
static const uint8_t *cv_fixed_ptr  = nullptr;  // what 0xC000 always sees
static uint8_t        cv_bank_first = 0;        // bank selected at reset
#endif

#if ENABLE_ACTIVISION
// Activision PCB: bank 0 fixed at 0x8000, a switchable bank at 0xC000, and a
// serial EEPROM bit-banged through write hotspots in the top page.
static bool           cv_activision = false;
static const uint8_t *cv_act_bank   = nullptr;   // what 0xC000 sees
#endif

#if ENABLE_MEGACART
static inline void cv_set_bank(uint8_t bank) {
    bank &= (uint8_t)cv_bank_mask;
    cv_bank_ptr = cv_rom + (uint32_t)bank * 0x4000u;
}
#endif

// Which half of the controller multiplexer is currently selected.
// false = joystick + right button, true = keypad + left button.
static bool keypad_mode = false;

#if ENABLE_SGM
// Super Game Module memory.
//
// 32 KB covering 0x0000-0x7FFF, indexed by address directly. It supersedes the
// base machine's 1 KB rather than sitting alongside it: with the upper window
// switched on, 0x6000-0x7FFF becomes real contiguous RAM instead of that 1 KB
// mirrored eight times.
//
// Both windows start switched OFF, so a cartridge that knows nothing about the
// module sees exactly the machine it expects.
static uint8_t sgm_ram[0x8000];
static bool    sgm_upper = false;   // 0x2000-0x7FFF, port 0x53 bit 0
static bool    sgm_lower = false;   // 0x0000-0x1FFF over the BIOS, port 0x7F

// Counts of what the game has actually asked the module for. A game that
// shows nothing and has never written any of these is not failing at SGM
// emulation -- it has not got as far as using the module.
static uint32_t sgm_w53 = 0;        // writes to port 0x53
static uint32_t sgm_w7f = 0;        // writes to port 0x7F
static uint32_t sgm_way = 0;        // writes to the AY at 0x50/0x51
#endif

// Previous state of the VDP interrupt line, for edge detection. A file-scope
// Diagnostics. A ColecoVision game's main loop waits on the vertical blank, so
// if these stop advancing while the CPU keeps running, the game is stuck
// waiting for an interrupt that is no longer arriving.
uint32_t cv_nmi_count = 0;

// Exposed for the debug overlay: the latched state of the interrupt line as
// the edge detector last saw it.
bool cv_prev_irq(void) { return vdp.irq; }

// Installed as the VDP's interrupt callback: the ColecoVision wires the VDP
// interrupt output straight to the Z80 /NMI.
static void cv_vdp_irq(void) {
    z80_set_nmi();
    cv_nmi_count++;
    cv_last_nmi_pc  = z80.pc.w;
    cv_reads_at_nmi = vdp_status_reads;
}

// State captured at the moment the last NMI was raised, so the interrupt that
// led to the deadlock can be examined after the fact. Once the machine is
// stuck no further interrupts occur, so the live counters stop telling us
// anything -- these preserve the last one.
uint16_t cv_last_nmi_pc    = 0;   // where the CPU was interrupted
uint32_t cv_reads_at_nmi   = 0;   // status-read count at that instant
uint16_t cv_nmi_vector     = 0;   // what the BIOS NMI hook pointed at

// ---------------------------------------------------------------------------
// The ColecoVision keypad returns a 4-bit code on D0-D3, active low. These are
// the codes the BIOS decoder expects.
// ---------------------------------------------------------------------------
static const uint8_t keypad_code[12] = {
    0x0A,   // 0
    0x0D,   // 1
    0x07,   // 2
    0x0C,   // 3
    0x02,   // 4
    0x03,   // 5
    0x0E,   // 6
    0x05,   // 7
    0x01,   // 8
    0x0B,   // 9
    0x09,   // *
    0x06,   // #
};

// ---------------------------------------------------------------------------
// Opcode Super Game Cartridge (OCM) mapper
// ---------------------------------------------------------------------------
// Four INDEPENDENT 8 KB windows, each with its own bank register, and the
// registers are set by WRITING the bank number to the top four addresses:
//
//   0xFFFC -> register 0, which maps at 0xA000-0xBFFF
//   0xFFFD -> register 1, which maps at 0xC000-0xDFFF
//   0xFFFE -> register 2, which maps at 0xE000-0xFFFF
//   0xFFFF -> register 3, which maps at 0x8000-0x9FFF
//
// Two things follow from that. It is nothing like a MegaCart, which has one
// switchable 16 KB window selected by READING 0xFFC0+n -- so a MegaCart select
// does nothing at all to one of these cartridges. And because the bank number
// arrives on the data bus rather than in the address, a reader that cannot
// drive the data bus cannot switch banks on the real hardware, whatever
// addresses it presents. The cartridge shield is such a reader.
//
// Ported from Gearcoleco's src/OCMMapper.h (Copyright (C) 2021 Ignacio
// Sanchez, GPL-3.0-or-later).
#if ENABLE_OCM
static bool     cv_ocm        = false;
static uint8_t  ocm_bank[4]   = { 0, 0, 0, 0 };
static uint32_t ocm_banks     = 0;      // 8 KB banks in the ROM
static uint8_t  ocm_last_bank = 0;
static uint8_t *ocm_eeprom    = nullptr;    // 1 KB, supplied by the loader

// What the database said about this ROM, so the loader can name it and warn
// about anything it cannot provide.
static const char *cv_db_title  = nullptr;
static bool        cv_needs_f18a = false;

// The CRC32 of the ROM as loaded, kept whether or not it was recognised.
//
// Shown to the user, because recognition is all-or-nothing: a dump that is
// padded, trimmed, or of another revision has a different CRC, gets no mapper,
// and fails exactly as it did before with nothing to say why. The number on
// screen can be compared against a published one.
static uint32_t    cv_rom_crc_v  = 0;
static uint32_t    cv_bios_crc_v = 0;

// Treat the next ROM as OCM whatever its CRC.
//
// For a cartridge dumped off the shield rather than loaded from a file: the
// dump is known to be OCM because bank writes are what produced it, and its
// CRC need not match any published one -- a dump of a different revision, or
// one whose bank order differs, is still an OCM cartridge.
static bool        cv_ocm_override = false;

// The cartridge's EEPROM is reached by a handshake written into
// 0xE000-0xFFFB: 0xAA, then 0x55, then a command.
enum { OCM_EEP_NONE = 0, OCM_EEP_INIT, OCM_EEP_STATUS, OCM_EEP_WRITE };
static uint8_t  ocm_eep_state = OCM_EEP_NONE;
static uint8_t  ocm_eep_pos   = 0;

// Reads of the EEPROM are only answered for a few frames after register 2 is
// pointed at the last bank, which is how the cartridge multiplexes the EEPROM
// into a window that is otherwise ROM.
static uint32_t ocm_eep_frames = 0;

// Set when the game stores a byte, so a save file is only written if there is
// something new in it.
static bool     ocm_eep_dirty  = false;

static inline uint8_t ocm_norm(uint8_t v) {
    return ocm_banks ? (uint8_t)(v % ocm_banks) : (uint8_t)0;
}

static inline uint8_t ocm_rom(uint32_t off) {
    return (cv_rom && off < cv_rom_len) ? cv_rom[off] : (uint8_t)0xFF;
}

// Called once per frame so the EEPROM read window expires on its own.
void cv_ocm_frame(void) {
    if (ocm_eep_frames) ocm_eep_frames--;
}

void cv_ocm_attach(uint8_t *eeprom_1k) {
    ocm_eeprom = eeprom_1k;
}

bool cv_rom_is_ocm(void)       { return cv_ocm; }
void cv_set_ocm_override(bool on) { cv_ocm_override = on; }
const char *cv_rom_db_title(void) { return cv_db_title; }
bool cv_rom_needs_f18a(void)   { return cv_needs_f18a; }
uint32_t cv_rom_crc(void)      { return cv_rom_crc_v; }
uint32_t cv_bios_crc(void)     { return cv_bios_crc_v; }
bool cv_ocm_dirty(void)       { return ocm_eep_dirty; }
void cv_ocm_clear_dirty(void) { ocm_eep_dirty = false; }
#endif

// ---------------------------------------------------------------------------
// Memory
// ---------------------------------------------------------------------------
uint8_t HOT(cv_bus_read)(uint16_t addr) {
    if (addr < 0x2000) {
#if ENABLE_SGM
        if (sgm_lower) return sgm_ram[addr];    // RAM switched in over the BIOS
#endif
        return cv_bios ? cv_bios[addr] : 0xFF;
    }
    if (addr < 0x6000) {
#if ENABLE_SGM
        if (sgm_upper) return sgm_ram[addr];
#endif
        return 0xFF;                            // unmapped expansion area
    }
    if (addr < 0x8000) {
#if ENABLE_SGM
        // With the SGM window open this is contiguous RAM, not the 1 KB
        // mirror -- a game relying on the mirror would see different memory,
        // which is exactly what switching the module in means.
        if (sgm_upper) return sgm_ram[addr];
#endif
        return cv_ram[addr & (CV_RAM_SIZE - 1)];
    }
#if ENABLE_ACTIVISION
    if (cv_activision) {
        if (addr < 0xC000) return cv_rom[addr - 0x8000];   // bank 0, fixed

        // The one address that reports the EEPROM: the cartridge returns a
        // byte that differs by the state of the data line, so the game reads
        // the line as bit 0.
        if (addr == 0xFF80) return eeprom_get_sda() ? 0x01 : 0x00;

        return cv_act_bank[addr - 0xC000];
    }
#endif
#if ENABLE_OCM
    if (cv_ocm) {
        if (addr < 0xA000) return ocm_rom((uint32_t)(addr - 0x8000) + (uint32_t)ocm_bank[3] * 0x2000u);
        if (addr < 0xC000) return ocm_rom((uint32_t)(addr - 0xA000) + (uint32_t)ocm_bank[0] * 0x2000u);
        if (addr < 0xE000) return ocm_rom((uint32_t)(addr - 0xC000) + (uint32_t)ocm_bank[1] * 0x2000u);

        // Status is reported at 0xE000 itself once the handshake has asked
        // for it; the game polls here to learn that a write finished.
        if ((addr & 0x0FFF) == 0 && ocm_eep_state == OCM_EEP_STATUS) return 0xFF;

        // The EEPROM shows through the bottom 512 bytes of this window, but
        // only while the read window is open and register 2 is on the last
        // bank. Outside that the same addresses are ordinary ROM.
        if (ocm_bank[2] == ocm_last_bank && (addr & 0x0FFF) < 0x0200 && ocm_eep_frames)
            return ocm_eeprom ? ocm_eeprom[addr & 0x03FF] : (uint8_t)0xFF;

        return ocm_rom((uint32_t)(addr - 0xE000) + (uint32_t)ocm_bank[2] * 0x2000u);
    }
#endif
#if ENABLE_MEGACART
    if (cv_bank_mask) {
        if (addr < 0xC000) return cv_fixed_ptr[addr - 0x8000];

        // Reading the top 64 bytes selects a bank. The byte returned comes
        // from the bank that is now mapped, since the select happens first.
        if (addr >= 0xFFC0) cv_set_bank((uint8_t)(addr & cv_bank_mask));
        return cv_bank_ptr[addr - 0xC000];
    }
#endif
    uint32_t off = (uint32_t)(addr - 0x8000);
    if (cv_rom && off < cv_rom_len) return cv_rom[off];
    return 0xFF;
}

void HOT(cv_bus_write)(uint16_t addr, uint8_t value) {
#if ENABLE_OCM
    // Everything the OCM mapper does lives at 0xE000 and above, and the value
    // written is what matters -- the opposite of the Activision hotspots
    // below, where the address carries the meaning and the value is ignored.
    if (cv_ocm && addr >= 0xE000) {
        if (addr >= 0xFFFC) {
            const int reg = addr & 3;
            if (addr == 0xFFFE) {
                // Pointing register 2 at the last bank opens the EEPROM read
                // window for three frames; pointing it anywhere else shuts it.
                ocm_eep_frames = (ocm_norm(value) == ocm_last_bank) ? 3u : 0u;
            }
            ocm_bank[reg] = ocm_norm(value);
            return;
        }

        // 0xE000-0xFFFB: the EEPROM handshake.
        if (value == 0xAA && ocm_eep_pos == 0) { ocm_eep_pos = 1; return; }
        if (value == 0x55 && ocm_eep_pos == 1) { ocm_eep_pos = 2; return; }
        if (ocm_eep_pos == 2) {
            switch (value) {
            case 0x80: ocm_eep_state = OCM_EEP_INIT; break;
            case 0x30: if (ocm_eep_state == OCM_EEP_INIT) ocm_eep_state = OCM_EEP_STATUS; break;
            case 0xA0: ocm_eep_state = OCM_EEP_WRITE; break;
            default:   break;                       // unknown command, ignored
            }
            ocm_eep_pos = 0;
            return;
        }
        if (ocm_eep_state == OCM_EEP_WRITE) {
            if (ocm_eeprom) {
                if (ocm_eeprom[addr & 0x03FF] != value) ocm_eep_dirty = true;
                ocm_eeprom[addr & 0x03FF] = value;
            }
            ocm_eep_state = OCM_EEP_NONE;
            return;
        }
        return;                                     // anything else: ignored
    }
#endif
#if ENABLE_ACTIVISION
    // Hotspots in the top page. These are WRITES, and the value does not
    // matter -- the address alone carries the meaning.
    if (cv_activision && addr >= 0xFF90) {
        switch (addr & 0xFFF0) {
        case 0xFF90: cv_act_bank = cv_rom + 1 * 0x4000u; return;
        case 0xFFA0: cv_act_bank = cv_rom + 2 * 0x4000u; return;
        case 0xFFB0: cv_act_bank = cv_rom + 3 * 0x4000u; return;
        case 0xFFC0: eeprom_set_scl(false); return;
        case 0xFFD0: eeprom_set_scl(true);  return;
        case 0xFFE0: eeprom_set_sda(false); return;
        case 0xFFF0: eeprom_set_sda(true);  return;
        default: break;
        }
    }
#endif
#if ENABLE_SGM
    if (addr < 0x2000) {
        if (sgm_lower) sgm_ram[addr] = value;
        return;                                 // otherwise it is BIOS ROM
    }
    if (addr < 0x6000) {
        if (sgm_upper) sgm_ram[addr] = value;
        return;
    }
    if (addr < 0x8000) {
        if (sgm_upper) sgm_ram[addr] = value;
        else           cv_ram[addr & (CV_RAM_SIZE - 1)] = value;
        return;
    }
#else
    if (addr >= 0x6000 && addr < 0x8000) {
        cv_ram[addr & (CV_RAM_SIZE - 1)] = value;
    }
#endif
    // Everything else is ROM or unmapped; writes are discarded.
}

// ---------------------------------------------------------------------------
// I/O
// ---------------------------------------------------------------------------
static inline uint8_t read_controller(int port) {
    const CVController &p = cv_pad[port];

    if (!keypad_mode) {
        // Joystick half: D0 up, D1 right, D2 down, D3 left, D6 left button.
        // Active low, D4/D5/D7 read high.
        uint8_t v = 0x7F;
        if (p.joy & CV_JOY_UP)    v &= (uint8_t)~0x01;
        if (p.joy & CV_JOY_RIGHT) v &= (uint8_t)~0x02;
        if (p.joy & CV_JOY_DOWN)  v &= (uint8_t)~0x04;
        if (p.joy & CV_JOY_LEFT)  v &= (uint8_t)~0x08;
        if (p.joy & CV_BTN_LEFT)  v &= (uint8_t)~0x40;
        return (uint8_t)(v | 0x30);
    }

    // Keypad half: D0-D3 key code, D6 right button.
    //
    // The two action buttons used to be the other way round, which mirrored
    // every left/right assignment in play. On the real controller the left
    // button shares D6 with the joystick and the right one with the keypad;
    // ares (cv/controller/gamepad) and SMS Plus (coleco_pio_r) agree.
    uint8_t v = 0x7F;
    if (p.keypad < 12) v = (uint8_t)((v & 0xF0) | keypad_code[p.keypad]);
    else               v = (uint8_t)((v & 0xF0) | 0x0F);
    if (p.joy & CV_BTN_RIGHT) v &= (uint8_t)~0x40;
    return (uint8_t)(v | 0x30);
}

uint8_t HOT(cv_bus_in)(uint16_t port) {
#if ENABLE_SGM
    if ((port & 0xFF) == 0x52) return ay_read_data();
#endif

    switch (port & 0xE0) {
    case 0xA0:
        return (port & 0x01) ? vdp_read_status() : vdp_read_data();
    case 0xE0:
        return read_controller((port & 0x02) ? 1 : 0);
    default:
        return 0xFF;
    }
}

void HOT(cv_bus_out)(uint16_t port, uint8_t value) {
#if ENABLE_SGM
    // The SGM's registers need a finer decode than the 0xE0 grouping below:
    // 0x50-0x53 all fall inside the 0x40 group, which the base machine leaves
    // unused, and 0x7F is inside the 0x60 group. Handled first so the coarse
    // switch never sees them.
    switch (port & 0xFF) {
    case 0x50: sgm_way++; ay_write_address(value); return;
    case 0x51: sgm_way++; ay_write_data(value);    return;
    case 0x53:
        // Bit 0 switches the 24 KB window at 0x2000-0x7FFF in.
        sgm_w53++;
        sgm_upper = (value & 0x01) != 0;
        return;
    case 0x7F:
        // Bit 1 CLEAR maps SGM RAM over the BIOS; set restores the BIOS. The
        // sense is inverted compared with port 0x53, which is a detail worth
        // stating because getting it backwards boots to a dead machine.
        sgm_w7f++;
        sgm_lower = (value & 0x02) == 0;
        return;
    default:
        break;
    }
#endif

    switch (port & 0xE0) {
    case 0x80:  keypad_mode = true;  break;
    case 0xC0:  keypad_mode = false; break;
    case 0xA0:
        if (port & 0x01) vdp_write_control(value);
        else             vdp_write_data(value);
        break;
    case 0xE0:
        psg_write(value);
        break;
    default:
        break;
    }
}

// ---------------------------------------------------------------------------
// Machine
// ---------------------------------------------------------------------------
bool cv_init(const uint8_t *bios, uint32_t bios_len) {
    // The VDP interrupt output goes straight to the Z80 /NMI on this machine.
    vdp_set_irq_callback(cv_vdp_irq);
    if (!bios || bios_len < CV_BIOS_SIZE) return false;
    cv_bios = bios;
    // Computed here rather than in the loader because cv_crc32() already
    // lives in this file, for ROM identification. Including game_db.h
    // elsewhere would duplicate its tables, and under copy_to_ram that
    // duplication costs RAM, not flash.
    cv_bios_crc_v = cv_crc32(bios, bios_len);
    z80_init();
    vdp_init();
    psg_init();
#if ENABLE_SGM
    ay_init();
#endif
    cv_reset();
    return true;
}

void cv_load_rom(const uint8_t *rom, uint32_t len) {
    cv_rom = rom;

#if ENABLE_OCM
    cv_ocm        = false;
    cv_db_title   = nullptr;
    cv_needs_f18a = false;

    // Checked before the other mappers, because an OCM ROM is an ordinary
    // power-of-two size and the MegaCart test below would claim it. Nothing in
    // the file says which mapper the PCB has, so the ROM has to be recognised
    // by its CRC -- see game_db.h.
    {
        cv_rom_crc_v = cv_crc32(rom, len);
        const CvGameDbEntry *e = cv_game_db_find(cv_rom_crc_v);
        if (cv_ocm_override || (e && (e->flags & GDB_OCM))) {
            cv_ocm        = true;
            cv_rom_len    = len;
            // Returning early would otherwise leave a previous game's mapper
            // flags set, and cv_bus_read() tests Activision before OCM -- so a
            // MegaCart or Activision cartridge loaded earlier in the session
            // would keep answering for this one.
#if ENABLE_ACTIVISION
            cv_activision = false;
#endif
#if ENABLE_MEGACART
            cv_bank_mask  = 0;
#endif
            ocm_banks     = len / 0x2000u;          // 8 KB banks
            ocm_last_bank = ocm_banks ? (uint8_t)((ocm_banks - 1) & 0xFF) : 0u;
            // Power-on mapping, which is what puts the cartridge header at
            // 0x8000 where the BIOS looks for it.
            ocm_bank[0]   = ocm_norm(3);
            ocm_bank[1]   = ocm_norm(2);
            ocm_bank[2]   = ocm_norm(1);
            ocm_bank[3]   = ocm_norm(0);
            ocm_eep_state = OCM_EEP_NONE;
            ocm_eep_pos   = 0;
            ocm_eep_frames = 0;
            cv_db_title    = e ? e->title : "Super Game Cartridge";
            cv_needs_f18a  = e ? ((e->flags & GDB_F18A) != 0) : false;
            return;
        }
    }
#endif

#if ENABLE_ACTIVISION
    cv_activision = false;

    // An Activision PCB is 64 KB with its header at offset 0, because bank 0
    // sits at 0x8000 where the BIOS looks. A 64 KB MegaCart keeps its header
    // at the start of its LAST bank instead, so the two never look alike.
    if (len == 0x10000u &&
        ((rom[0] == 0xAA && rom[1] == 0x55) || (rom[0] == 0x55 && rom[1] == 0xAA))) {
        cv_activision = true;
        cv_act_bank   = rom + 0x4000u;      // bank 1 until the game says
        cv_rom_len    = len;
        return;
    }
#endif

#if ENABLE_MEGACART
    cv_bank_mask = 0;

    // A MegaCart is a whole number of 16 KB banks, and that number is a power
    // of two because the bank select is an address mask rather than a counter.
    //
    // "Whole number" is now enforced, not just asserted. Dumps are sometimes a
    // few bytes long -- Moon Patrol arrives as 32772, four 0xFF bytes past
    // 32 KB -- and integer division hid the remainder: 32772/0x4000 is 2, a
    // power of two, so a plain 32 KB cartridge was mapped as a two-bank
    // MegaCart. That puts the file's second half fixed at 0x8000, where the
    // BIOS then finds no AA 55 header and reports no cartridge at all. The
    // tail is dropped by the clamp at the end of this function instead.
    const uint32_t banks = len / 0x4000u;
    if (len > CV_ROM_MAX && (len % 0x4000u) == 0 &&
        banks >= 2 && (banks & (banks - 1)) == 0) {
        cv_bank_mask  = banks - 1;
        cv_fixed_ptr  = rom + (banks - 1) * 0x4000u;
        cv_rom_len    = len;

        // No need to hunt for the header any more. The last bank is
        // permanently at 0x8000, so whatever header the cartridge has is
        // visible from the start whichever bank is selected.
        //
        // The switchable window starts at bank 0; games set it themselves
        // before relying on it.
        cv_bank_first = 0;
        cv_set_bank(cv_bank_first);
        return;
    }
#endif

    cv_rom_len = (len > CV_ROM_MAX) ? CV_ROM_MAX : len;
}

void cv_reset(void) {
    memset(cv_ram, 0, sizeof(cv_ram));
    memset(cv_pad, 0, sizeof(cv_pad));
    cv_nmi_count = 0;
    cv_pad[0].keypad = CV_KEY_NONE;
    cv_pad[1].keypad = CV_KEY_NONE;
    keypad_mode = false;
#if ENABLE_OCM
    // The mapping goes back to power-on, as the hardware does. The EEPROM's
    // contents survive, being the save file.
    if (cv_ocm) {
        ocm_bank[0]    = ocm_norm(3);
        ocm_bank[1]    = ocm_norm(2);
        ocm_bank[2]    = ocm_norm(1);
        ocm_bank[3]    = ocm_norm(0);
        ocm_eep_state  = OCM_EEP_NONE;
        ocm_eep_pos    = 0;
        ocm_eep_frames = 0;
    }
#endif
#if ENABLE_ACTIVISION
    if (cv_activision) { cv_act_bank = cv_rom + 0x4000u; eeprom_reset(); }
#endif
#if ENABLE_MEGACART
    if (cv_bank_mask) cv_set_bank(cv_bank_first);
#endif
#if ENABLE_SGM
    // The module's RAM keeps its contents across a soft reset, as the hardware
    // does, but the mapping goes back to a plain ColecoVision -- otherwise a
    // standard cartridge loaded after an SGM one would boot with RAM sitting
    // over its BIOS.
    sgm_upper = false;
    sgm_lower = false;
    sgm_w53 = sgm_w7f = sgm_way = 0;
    ay_reset();
#endif
    z80_reset();
    vdp_reset();
    psg_reset();
}

// Render the machine's audio: the ColecoVision's own SN76489, plus the SGM's
// AY-3-8910 mixed over it when a game has used it. Callers use this rather
// than psg_render() directly so they do not have to know whether the module is
// switched in.
uint32_t cv_rom_banks(void) {
#if ENABLE_MEGACART
    return cv_bank_mask ? (cv_bank_mask + 1) : 0;
#else
    return 0;
#endif
}

uint32_t cv_rom_boot_bank(void) {
#if ENABLE_MEGACART
    return cv_bank_first;
#else
    return 0;
#endif
}

uint32_t cv_rom_cur_bank(void) {
#if ENABLE_MEGACART
    if (!cv_bank_mask || !cv_rom) return 0;
    return (uint32_t)((cv_bank_ptr - cv_rom) / 0x4000u);
#else
    return 0;
#endif
}

bool cv_rom_has_eeprom(void) {
#if ENABLE_OCM
    if (cv_ocm) return true;        // 1 KB on the cartridge itself
#endif
#if ENABLE_ACTIVISION
    return cv_activision;
#else
    return false;
#endif
}

void cv_render_audio(int16_t *buf, int count) {
    psg_render(buf, count);
#if ENABLE_SGM
    ay_mix(buf, count);
#endif
}

void HOT(cv_run_scanline)(uint16_t *line_dest) {
    // Render the line and settle the interrupt FIRST, then run the CPU.
    //
    // The old order ran a whole scanline of CPU time before looking at the VDP,
    // so an interrupt raised at the end of the active display was not delivered
    // until 228 T-states later -- and the handler saw a VDP that had already
    // moved on. Games that read the status register expecting to catch the
    // frame flag could miss it, and anything racing the raster drifted by a
    // line. Checking first bounds the latency to a single instruction.
    vdp_scanline(line_dest);

    // The NMI is raised by the VDP callback installed in cv_init(), at the
    // instant the interrupt line asserts -- not sampled here.
    //
    // This used to be a per-scanline poll of vdp.irq with a remembered
    // previous value. The CPU can read the status register and rewrite
    // register 1 several times within a single scanline, so the line could go
    // asserted -> released -> asserted between two samples. Both samples read
    // "asserted", no edge was seen, no NMI was raised, and with nothing left
    // to read the status register the line stayed asserted permanently. The
    // game then waited forever on a vblank flag its handler never got to set.

    z80_run(CV_CYCLES_PER_LINE);
}

void HOT(cv_run_frame)(uint16_t *fb, int stride) {
#if ENABLE_OCM
    // The cartridge's EEPROM read window is measured in frames, so it is aged
    // here rather than asking the loader to remember to do it.
    if (cv_ocm) cv_ocm_frame();
#endif
    for (int y = 0; y < CV_LINES_PER_FRAME; y++) {
        uint16_t *dest = (vdp.line < VDP_ACTIVE_H && fb)
                       ? (fb + (size_t)vdp.line * stride)
                       : nullptr;
        cv_run_scanline(dest);
    }
}

#if ENABLE_SGM
// Super Game Module activity, for the debug overlay. Reports the current
// mapping and how many times the game has written each of the module's
// registers, which separates "the module is emulated wrongly" from "the game
// never used the module".
void cv_sgm_debug(bool *upper, bool *lower,
                  uint32_t *w53, uint32_t *w7f, uint32_t *way) {
    if (upper) *upper = sgm_upper;
    if (lower) *lower = sgm_lower;
    if (w53)   *w53   = sgm_w53;
    if (w7f)   *w7f   = sgm_w7f;
    if (way)   *way   = sgm_way;
}
#endif
