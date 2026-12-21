// menu.cpp -- "Select Game Cartridge" browser
//
// Scans coleco/ on the SD card for *.ROM and presents a scrolling list. Layout
// follows the same idea as the menus in fhoedemakers' pico-infonesPlus /
// pico-snesPlus: a title bar, a paged file list with a highlighted row, and a
// status line showing what is connected.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "menu.h"
#include "font8x8.h"
#include "logo.h"
#include "config.h"
#include "../hw/video_hstx.h"
#include "../hw/usb_host.h"
#include "../hw/usb_msc.h"
#include "../hw/audio.h"
#include "../hw/cart_reader.h"
#include "../hw/sfx.h"
#include "../hw/hdmi_audio.h"

#include "pico/stdlib.h"
#include <string.h>
#include <strings.h>
#include <stdio.h>

extern "C" {
#include "ff.h"
}

// ---------------------------------------------------------------------------
// Palette
// ---------------------------------------------------------------------------
#define COL_BG        RGB565(  8,  12,  32)
#define COL_TITLE_BG  RGB565( 32,  56, 140)
#define COL_TITLE_FG  RGB565(255, 255, 255)
#define COL_TEXT      RGB565(200, 208, 224)
#define COL_DIM       RGB565(110, 120, 145)
#define COL_SEL_BG    RGB565(220, 170,  40)
#define COL_SEL_FG    RGB565( 16,  16,  24)
#define COL_ACCENT    RGB565( 90, 200, 120)
#define COL_ERROR     RGB565(230,  90,  80)

#define CHAR_W 8
#define CHAR_H 8
#define COLS   (FB_WIDTH / CHAR_W)      // 40
#define ROWS   (FB_HEIGHT / CHAR_H)     // 30

#define LIST_TOP_ROW  5
#define LIST_ROWS     20

#if SHOW_HID_DEBUG
  #define FOOTER_ROWS 4
  #define ROW_HELP    (ROWS - 4)
  #define ROW_STATUS  (ROWS - 3)
#else
  #define FOOTER_ROWS 3
  #define ROW_HELP    (ROWS - 3)
  #define ROW_STATUS  (ROWS - 1)
#endif

// ---------------------------------------------------------------------------
// Text helpers
// ---------------------------------------------------------------------------
// Global brightness, 0..16, applied by the two pixel writers below and by the
// fill helpers draw_frame() uses. It exists so a screen can be drawn dark and
// then redrawn progressively brighter: fading IN cannot be done by scaling the
// framebuffer, because the original is gone the moment it is scaled down, and
// there is no room for a second 150 KB copy to fade from.
static uint8_t s_dim = 16;

#if TITLE_SEQUENCE
// Set by the title sequence: the next cartridge menu is faded up rather than
// appearing at once. Cleared as soon as it is used.
static bool s_menu_fade_in = false;
#endif

static inline uint16_t dim565(uint16_t c) {
    if (s_dim >= 16) return c;
    if (s_dim == 0)  return 0;
    const uint32_t r = ((c >> 11) & 0x1F) * s_dim / 16;
    const uint32_t g = ((c >>  5) & 0x3F) * s_dim / 16;
    const uint32_t b = ( c        & 0x1F) * s_dim / 16;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static void fill_dim(int x, int y, int w, int h, uint16_t c) {
    video_fill_rect(x, y, w, h, dim565(c));
}

static void clear_dim(uint16_t c) { video_clear(dim565(c)); }

static void draw_char(int x, int y, char c, uint16_t fg, uint16_t bg,
                      bool draw_bg) {
    if (c < FONT_FIRST_CHAR || c > FONT_LAST_CHAR) c = ' ';
    const uint8_t *g = font8x8[c - FONT_FIRST_CHAR];
    fg = dim565(fg);
    bg = dim565(bg);
    for (int row = 0; row < 8; row++) {
        uint8_t bits = g[row];
        for (int col = 0; col < 8; col++) {
            if (bits & (0x80 >> col))      video_set_pixel(x + col, y + row, fg);
            else if (draw_bg)              video_set_pixel(x + col, y + row, bg);
        }
    }
}

// Copy the logo into the framebuffer at pixel position (x, y), clipped to the
// screen. Straight RGB565 copy; the image carries its own black background.
static void draw_logo(int x, int y) {
    for (int r = 0; r < LOGO_H; r++) {
        const int fy = y + r;
        if (fy < 0 || fy >= FB_HEIGHT) continue;
        for (int c = 0; c < LOGO_W; c++) {
            const int fx = x + c;
            if (fx < 0 || fx >= FB_WIDTH) continue;
            video_set_pixel(fx, fy, dim565(logo_rgb565[r * LOGO_W + c]));
        }
    }
}

// Where the logo sits on the menu. The image carries a column of black padding
// before its first lit pixel, so it is drawn one pixel left of the text column
// to make the letters line up with the header beneath.
#define LOGO_MENU_X   (1 * CHAR_W - LOGO_INK_X)
#define LOGO_MENU_Y   0

#if MENU_SAVER_TIMEOUT_S > 0
// Bounce the logo around the screen, position derived from elapsed time.
//
// Computed from the clock rather than stepped each frame: the menu loop does
// not run at a fixed rate, so accumulating a per-iteration delta would make
// the speed depend on how busy the loop happens to be, and rounding would
// drift over the minutes this runs for. A triangle wave over elapsed time is
// exact and needs no state.
//
// Integer arithmetic throughout, in milliseconds. half_y is the time for one
// top-to-bottom sweep; the horizontal half-period is scaled from it so both
// axes move at the same pixels per second.
static void saver_position(uint32_t elapsed_ms, int *out_x, int *out_y) {
    const int range_y = FB_HEIGHT - LOGO_H;
    const int range_x = FB_WIDTH  - LOGO_W;

    const uint32_t half_y = (uint32_t)MENU_SAVER_BOUNCE_S * 1000u;
    // half_x / half_y == range_x / range_y, so the speeds match.
    const uint32_t half_x = range_x > 0
        ? (uint32_t)((uint64_t)half_y * (uint32_t)range_x / (uint32_t)range_y)
        : 1u;

    // Start where the logo already is on the menu, so switching to the saver
    // looks like the rest of the screen falling away rather than the logo
    // jumping to a corner.
    //
    // Each axis needs its own phase offset: one time shift would move both
    // together, and the menu position does not lie on the diagonal the logo
    // would otherwise be travelling along.
    int start_x = LOGO_MENU_X, start_y = LOGO_MENU_Y;
    if (start_x < 0) start_x = 0;
    if (start_x > range_x) start_x = range_x;
    if (start_y < 0) start_y = 0;
    if (start_y > range_y) start_y = range_y;

    // Rounded UP. The position is recovered from the offset by this same
    // division in reverse, and truncating both ways loses a pixel -- the logo
    // would start one pixel left of where the menu drew it and visibly twitch
    // at the changeover.
    const uint32_t off_x = range_x > 0
        ? (uint32_t)(((uint64_t)start_x * half_x + (uint32_t)range_x - 1u)
                     / (uint32_t)range_x) : 0u;
    const uint32_t off_y = range_y > 0
        ? (uint32_t)(((uint64_t)start_y * half_y + (uint32_t)range_y - 1u)
                     / (uint32_t)range_y) : 0u;

    // Triangle wave: sweep one way over a half period, back over the next.
    const uint32_t py = (elapsed_ms + off_y) % (half_y * 2u);
    const uint32_t px = (elapsed_ms + off_x) % (half_x * 2u);
    int y = (int)((uint64_t)(py % half_y) * (uint32_t)range_y / half_y);
    int x = (int)((uint64_t)(px % half_x) * (uint32_t)range_x / half_x);
    if (py >= half_y) y = range_y - y;
    if (px >= half_x) x = range_x - x;

    *out_x = x;
    *out_y = y;
}

// Number of steps the fade is divided into. Each step scales the framebuffer
// once, so this trades smoothness against work per frame; 32 is imperceptibly
// smooth at half a second and costs about 3 ms a step.
#define SAVER_FADE_STEPS 32

// Darken everything except the logo by one step of a linear fade.
//
// Scaling in place, with no copy of the original: there is no room for a
// second 150 KB framebuffer. To land on original*(1 - i/N) at step i, given
// the buffer already holds original*(1 - (i-1)/N), the factor for this step is
// (N-i)/(N-i+1) -- which is exact and reaches zero on the final step.
//
// Rows are split around the logo rather than testing every pixel, so the inner
// loops stay tight.
static void saver_fade_step(int step, int logo_x, int logo_y) {
    const int rem = SAVER_FADE_STEPS - step;         // numerator
    const int den = rem + 1;
    uint16_t *fb = video_framebuffer();

    for (int y = 0; y < FB_HEIGHT; y++) {
        const bool spans_logo = (y >= logo_y && y < logo_y + LOGO_H);
        int x = 0;
        while (x < FB_WIDTH) {
            int run_end = FB_WIDTH;
            if (spans_logo) {
                if (x < logo_x)               run_end = logo_x;
                else if (x < logo_x + LOGO_W) { x = logo_x + LOGO_W; continue; }
            }
            uint16_t *p = &fb[y * FB_WIDTH + x];
            for (int i = 0; i < run_end - x; i++) {
                const uint16_t c = p[i];
                const uint32_t r = ((c >> 11) & 0x1F) * rem / den;
                const uint32_t g = ((c >>  5) & 0x3F) * rem / den;
                const uint32_t b = ( c        & 0x1F) * rem / den;
                p[i] = (uint16_t)((r << 11) | (g << 5) | b);
            }
            x = run_end;
        }
    }
}

// Paint everything except the logo black. Used to finish the fade, since
// integer rounding can leave a pixel or two just above zero.
static void saver_clear_around_logo(int x, int y) {
    if (y > 0)
        video_fill_rect(0, 0, FB_WIDTH, y, RGB565(0, 0, 0));
    if (y + LOGO_H < FB_HEIGHT)
        video_fill_rect(0, y + LOGO_H, FB_WIDTH, FB_HEIGHT - (y + LOGO_H),
                        RGB565(0, 0, 0));
    if (x > 0)
        video_fill_rect(0, y, x, LOGO_H, RGB565(0, 0, 0));
    if (x + LOGO_W < FB_WIDTH)
        video_fill_rect(x + LOGO_W, y, FB_WIDTH - (x + LOGO_W), LOGO_H,
                        RGB565(0, 0, 0));
}

#if TITLE_SEQUENCE
// ---------------------------------------------------------------------------
// Boot title sequence
// ---------------------------------------------------------------------------
#define TITLE_X  ((FB_WIDTH  - LOGO_W) / 2)
#define TITLE_Y  ((FB_HEIGHT - LOGO_H) / 2)

// Draw the logo with a brightness scale and an optional band of light.
//
//   bright  0..16, scales every channel -- the fade in and out
//   sweep_x centre of the highlight in logo-local pixels; anything outside
//           -SWEEP_HALF..LOGO_W+SWEEP_HALF leaves the logo untouched
//
// The highlight pushes colours toward white rather than adding a constant, so
// it brightens the dark outline as much as the lit letters and cannot wrap
// round on a channel that is already at maximum.
#define TITLE_SWEEP_HALF 28

static void draw_logo_lit(int bright, int sweep_x) {
    for (int r = 0; r < LOGO_H; r++) {
        const int fy = TITLE_Y + r;
        if (fy < 0 || fy >= FB_HEIGHT) continue;
        for (int c = 0; c < LOGO_W; c++) {
            const int fx = TITLE_X + c;
            if (fx < 0 || fx >= FB_WIDTH) continue;

            const uint16_t src = logo_rgb565[r * LOGO_W + c];
            uint32_t rr = ((src >> 11) & 0x1F) * (uint32_t)bright / 16u;
            uint32_t gg = ((src >>  5) & 0x3F) * (uint32_t)bright / 16u;
            uint32_t bb = ( src        & 0x1F) * (uint32_t)bright / 16u;

            // Light the logo's INK only, never its background.
            //
            // Lighting every pixel made the highlight a visible rectangle
            // sliding over the black, which read as blocky. The background and
            // the insides of the letters are pure black in the source, so
            // testing for that isolates the ink exactly, with no threshold to
            // pick.
            if (src != 0) {
                int d = c - sweep_x;
                if (d < 0) d = -d;
                if (d < TITLE_SWEEP_HALF) {
                    // Squared falloff rather than linear: the band then fades
                    // out gradually at its edges instead of ending on a hard
                    // line, which is the other half of the blockiness.
                    const uint32_t lin = (uint32_t)(TITLE_SWEEP_HALF - d);
                    const uint32_t k   = lin * lin * 255u
                                       / (TITLE_SWEEP_HALF * TITLE_SWEEP_HALF);
                    rr += (0x1Fu - rr) * k / 255u;
                    gg += (0x3Fu - gg) * k / 255u;
                    bb += (0x1Fu - bb) * k / 255u;
                }
            }
            video_set_pixel(fx, fy, (uint16_t)((rr << 11) | (gg << 5) | bb));
        }
    }
}

// True if anything is pressed. Used to abandon the sequence.
static bool title_any_input(void) {
    if ((usb_host_raw_buttons(0) | usb_host_raw_buttons(1)) != 0) return true;
    if (!gpio_get(PIN_BUTTON1)) return true;
    if (!gpio_get(PIN_BUTTON2)) return true;
    if (!gpio_get(PIN_BUTTON3)) return true;
    return false;
}

// Wait for one frame, servicing USB so the host stack is not starved and a
// controller plugged in during the titles still enumerates.
// Push any sound that is playing into the HDMI audio queue.
//
// Structured exactly like the emulator's pump, and for the same two reasons.
//
// Samples that the queue will not take are KEPT, not dropped. sfx_render()
// advances the playback position as it fills a buffer, so discarding the
// remainder loses that audio for good and moves the sound on regardless --
// it plays through faster and ends early, which is what turned a 1.8 second
// chime into a chirp.
//
// And the refill is capped. Without a limit, one pass can run away through
// the whole sample while the queue refuses everything, emptying the sound
// into nowhere in a single frame.
#if AUDIO_SINK == AUDIO_SINK_HDMI
static void title_pump_audio(void) {
    static int16_t pend[128];
    static int     pend_len = 0;

    for (int guard = 0; guard < 16; guard++) {
        if (hdmi_audio_queue_level() >= HDMI_AUDIO_QUEUE_TARGET) break;

        if (pend_len == 0) {
            if (!sfx_active()) break;
            sfx_render(pend, (int)(sizeof(pend) / sizeof(pend[0])));
            pend_len = (int)(sizeof(pend) / sizeof(pend[0]));
        }

        const int used = hdmi_audio_submit(pend, pend_len);
        if (used <= 0) break;                 // queue full; keep the rest

        if (used < pend_len)
            memmove(pend, pend + used, (size_t)(pend_len - used) * sizeof(pend[0]));
        pend_len -= used;
    }
}
#endif

// Wait for one frame, servicing USB so the host stack is not starved and a
// controller plugged in during the titles still enumerates.
static void title_next_frame(void) {
#if AUDIO_SINK == AUDIO_SINK_HDMI
    // Pump before waiting as well as during: if this is called just after a
    // frame boundary the loop below may not run at all, and the queue would
    // go a whole frame without a refill.
    title_pump_audio();
#endif
    const uint32_t f = video_frames_rendered();
    while (video_frames_rendered() == f) {
        usb_host_task();
        usb_msc_task();
#if AUDIO_SINK == AUDIO_SINK_HDMI
        title_pump_audio();
#endif
        tight_loop_contents();
    }
}

void menu_title_sequence(void) {
    // The USB drive screen owns the display; do not paint over it.
    if (usb_msc_host_connected()) return;

    video_clear(RGB565(0, 0, 0));

    const uint32_t sync_ms  = TITLE_SYNC_DELAY_MS;
    const uint32_t fade_in  = TITLE_FADE_IN_MS;
    const uint32_t sw_delay = TITLE_SWEEP_DELAY_MS;
    const uint32_t sweep    = TITLE_SWEEP_MS;
    const uint32_t hold     = TITLE_HOLD_MS;
    const uint32_t fade_out = TITLE_FADE_OUT_MS;
    const uint32_t total    = sync_ms + fade_in + sw_delay + sweep
                            + hold + fade_out;

    const absolute_time_t t0 = get_absolute_time();
    bool abandoned     = false;
    bool chime_started = false;

    for (;;) {
        title_next_frame();

        if (title_any_input()) { abandoned = true; break; }

        const uint32_t t = (uint32_t)
            (absolute_time_diff_us(t0, get_absolute_time()) / 1000);
        if (t >= total) break;

        // The chime starts once, its own delay after the fade completes --
        // separate from the sweep's delay so the two can be moved apart,
        // though they default to the same value and so begin together.
        //
        // Nothing waits for it: the animation carries on over it, and it is
        // left to finish under whatever comes next.
        if (!chime_started && t >= sync_ms &&
            (t - sync_ms) >= fade_in + (uint32_t)TITLE_SOUND_DELAY_MS) {
            chime_started = true;
            sfx_play_start();
        }

        int bright  = 16;
        int sweep_x = -1000;                 // far away: no highlight

        if (t < sync_ms) {
            // Hold black while the display locks on. Nothing is drawn, so the
            // fade below starts from a genuinely blank screen.
            bright = 0;
        } else if (t - sync_ms < fade_in) {
            bright = (int)((uint64_t)(t - sync_ms) * 16 / (fade_in ? fade_in : 1));
        } else if (t - sync_ms < fade_in + sw_delay) {
            // Logo is fully up; hold it a moment before the light crosses.
        } else if (t - sync_ms < fade_in + sw_delay + sweep) {
            // Start and finish clear of the logo so the band enters and
            // leaves rather than appearing on top of it.
            const uint32_t st = (t - sync_ms) - fade_in - sw_delay;
            sweep_x = (int)(-TITLE_SWEEP_HALF
                      + (int64_t)st * (LOGO_W + 2 * TITLE_SWEEP_HALF)
                        / (sweep ? sweep : 1));
        } else if (t - sync_ms < fade_in + sw_delay + sweep + hold) {
            // Hold: nothing to vary.
        } else {
            const uint32_t ft = (t - sync_ms)
                              - (fade_in + sw_delay + sweep + hold);
            bright = 16 - (int)((uint64_t)ft * 16 / (fade_out ? fade_out : 1));
            if (bright < 0) bright = 0;
        }

        draw_logo_lit(bright, sweep_x);

    }


    // Either way the screen ends black, so the menu fades up from nothing.
    video_clear(RGB565(0, 0, 0));
    s_menu_fade_in = !abandoned;
}
#endif  // TITLE_SEQUENCE

// Draw one frame of the screen saver.
//
// There is a single framebuffer and the display scans it continuously, so a
// clear-then-redraw leaves a window in which the scanout can read a screen
// with no logo on it. That showed up as the logo flickering roughly once a
// second -- the beat between the redraw rate and the 60 Hz refresh.
//
// Instead the logo is drawn at its NEW position first, and only then is the
// part of the OLD rectangle it no longer covers painted out. The logo is
// therefore present in the framebuffer at every instant, and the erase touches
// a sliver about one pixel wide rather than the whole screen.
static void draw_saver(uint32_t elapsed_ms, bool first_frame) {
    static int ox = 0, oy = 0;

    int x, y;
    saver_position(elapsed_ms, &x, &y);

    if (first_frame) {
        // The fade stage has already blacked out everything but the logo, and
        // the logo is sitting at exactly this position, so there is nothing to
        // draw -- just adopt it as the starting point.
        ox = x; oy = y;
        return;
    }

    if (x == ox && y == oy) return;          // nothing moved; leave it alone

    draw_logo(x, y);

    // Paint out the old rectangle minus the new one: up to four strips, none
    // of which overlaps the logo just drawn.
    const int ix0 = (ox > x) ? ox : x;                    // intersection
    const int ix1 = ((ox + LOGO_W) < (x + LOGO_W)) ? (ox + LOGO_W) : (x + LOGO_W);
    const int iy0 = (oy > y) ? oy : y;
    const int iy1 = ((oy + LOGO_H) < (y + LOGO_H)) ? (oy + LOGO_H) : (y + LOGO_H);

    if (ix0 >= ix1 || iy0 >= iy1) {
        // No overlap at all -- erase the whole of the old position.
        video_fill_rect(ox, oy, LOGO_W, LOGO_H, RGB565(0, 0, 0));
    } else {
        if (iy0 > oy)
            video_fill_rect(ox, oy, LOGO_W, iy0 - oy, RGB565(0, 0, 0));
        if (iy1 < oy + LOGO_H)
            video_fill_rect(ox, iy1, LOGO_W, (oy + LOGO_H) - iy1, RGB565(0, 0, 0));
        if (ix0 > ox)
            video_fill_rect(ox, iy0, ix0 - ox, iy1 - iy0, RGB565(0, 0, 0));
        if (ix1 < ox + LOGO_W)
            video_fill_rect(ix1, iy0, (ox + LOGO_W) - ix1, iy1 - iy0, RGB565(0, 0, 0));
    }

    ox = x; oy = y;
}
#endif

static void draw_text(int col, int row, const char *s, uint16_t fg,
                      uint16_t bg, bool draw_bg) {
    int x = col * CHAR_W, y = row * CHAR_H;
    while (*s && x < FB_WIDTH) {
        draw_char(x, y, *s++, fg, bg, draw_bg);
        x += CHAR_W;
    }
}

static void draw_text_centered(int row, const char *s, uint16_t fg,
                               uint16_t bg, bool draw_bg) {
    int len = (int)strlen(s);
    int col = (COLS - len) / 2;
    if (col < 0) col = 0;
    draw_text(col, row, s, fg, bg, draw_bg);
}

// ---------------------------------------------------------------------------
// ROM list
// ---------------------------------------------------------------------------
struct RomList {
    char     name[MAX_ROM_ENTRIES][MAX_FILENAME_LEN];
    uint32_t size[MAX_ROM_ENTRIES];
    int      count;
};

static RomList roms;

static bool has_rom_extension(const char *name) {
    size_t n = strlen(name);
    size_t e = strlen(ROM_EXTENSION);
    if (n <= e) return false;
    const char *tail = name + n - e;
    for (size_t i = 0; i < e; i++) {
        char a = tail[i], b = ROM_EXTENSION[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 32);
        if (b >= 'a' && b <= 'z') b = (char)(b - 32);
        if (a != b) return false;
    }
    return true;
}

static void sort_roms(void) {
    // Insertion sort: the list is small and usually near-sorted from the FAT.
    for (int i = 1; i < roms.count; i++) {
        char tmp_name[MAX_FILENAME_LEN];
        uint32_t tmp_size = roms.size[i];
        strcpy(tmp_name, roms.name[i]);
        int j = i - 1;
        while (j >= 0 && strcasecmp(roms.name[j], tmp_name) > 0) {
            strcpy(roms.name[j + 1], roms.name[j]);
            roms.size[j + 1] = roms.size[j];
            j--;
        }
        strcpy(roms.name[j + 1], tmp_name);
        roms.size[j + 1] = tmp_size;
    }
}

int menu_scan_roms(void) {
    roms.count = 0;

    DIR dir;
    FILINFO fno;
    if (f_opendir(&dir, COLECO_DIR) != FR_OK) return -1;

    while (roms.count < MAX_ROM_ENTRIES) {
        if (f_readdir(&dir, &fno) != FR_OK) break;
        if (fno.fname[0] == 0) break;
        if (fno.fattrib & (AM_DIR | AM_HID | AM_SYS)) continue;
        if (!has_rom_extension(fno.fname)) continue;

        strncpy(roms.name[roms.count], fno.fname, MAX_FILENAME_LEN - 1);
        roms.name[roms.count][MAX_FILENAME_LEN - 1] = 0;
        roms.size[roms.count] = (uint32_t)fno.fsize;
        roms.count++;
    }
    f_closedir(&dir);

    sort_roms();
    return roms.count;
}

// ---------------------------------------------------------------------------
// Screen drawing
// ---------------------------------------------------------------------------
// Version and build, right-justified in the title band.
//
// Shared by the ROM browser and the boot menu so the two cannot drift apart,
// and so the width constraint is reasoned about once: there are 15 character
// cells to the right of the logo, and this uses 14.
static void draw_version_tag(void) {
    char tag[24];
    snprintf(tag, sizeof(tag), "v%s %s", ACJ_VERSION, ACJ_BUILD_ID);

    const int x = FB_WIDTH - (int)strlen(tag) * CHAR_W - 4;
    const int y = (LOGO_H - CHAR_H) / 2;
    for (int i = 0; tag[i]; i++)
        draw_char(x + i * CHAR_W, y, tag[i], COL_DIM, RGB565(0, 0, 0), false);
}

static void (*media_changed_cb)(void) = nullptr;

void menu_set_media_changed_cb(void (*cb)(void)) { media_changed_cb = cb; }

#if SHOW_BIOS_CRC
// Which BIOS loaded, for the footer. Pushed in by the loader rather than
// reached for, so this file needs nothing from main.cpp.
static char     bios_name[24] = { 0 };
static uint32_t bios_crc      = 0;

void menu_set_bios_info(const char *name, uint32_t crc) {
    bios_name[0] = '\0';
    if (name) {
        strncpy(bios_name, name, sizeof(bios_name) - 1);
        bios_name[sizeof(bios_name) - 1] = '\0';
    }
    bios_crc = crc;
}

// Row ROWS-2: the only footer row with nothing else on it. Already inside the
// fill_dim() that clears the footer each frame, so it needs no clearing of its
// own, and it sits with the other machine metadata rather than competing with
// the list.
static void draw_bios_info(void) {
    if (!bios_name[0]) return;
#if SHOW_HID_DEBUG
    // With the HID readout on, the footer grows upward and rows ROWS-2 and
    // ROWS-1 carry the raw report. The checksum gives way: it is reference
    // information, the report is a live measurement.
    return;
#else
    char line[COLS + 1];
    snprintf(line, sizeof(line), "BIOS %s  %08lX",
             bios_name, (unsigned long)bios_crc);
    draw_text_centered(ROWS - 2, line, COL_DIM, COL_BG, false);
#endif
}
#endif

static void draw_frame(int selected, int scroll, const char *status,
                       uint16_t status_col) {
    clear_dim(COL_BG);

    // Title band: the logo, left-aligned with the list header, and the build
    // ID on the right. The band is LOGO_H tall -- three text rows -- so the
    // header on row 3 sits directly beneath it.
    //
    // The band is black rather than the blue used elsewhere because the logo
    // was drawn on black -- its bevels and the insides of its letters are all
    // black-backed, so on any other colour it would sit in a black box.
    fill_dim(0, 0, FB_WIDTH, LOGO_H, RGB565(0, 0, 0));
    // Positioned so the logo's letters -- not the edge of the image, which has
    // a column of black padding -- start at the same x as the "SELECT GAME
    // CARTRIDGE" header, which is drawn at text column 1.
    draw_logo(LOGO_MENU_X, LOGO_MENU_Y);
    // Version and build stay on screen so a stale flash is obvious at a
    // glance.
    draw_version_tag();

    if (roms.count == 0) {
        draw_text_centered(11, "No .ROM files found in /coleco", COL_ERROR, COL_BG, false);
        draw_text_centered(13, "Connect USB-C and drop ROMs onto", COL_DIM, COL_BG, false);
        draw_text_centered(14, "the drive, then eject and reset.", COL_DIM, COL_BG, false);
    } else {
        char buf[COLS + 1];
        for (int i = 0; i < LIST_ROWS; i++) {
            int idx = scroll + i;
            if (idx >= roms.count) break;

            int row = LIST_TOP_ROW + i;
            bool sel = (idx == selected);

            if (sel) fill_dim(0, row * CHAR_H, FB_WIDTH, CHAR_H, COL_SEL_BG);

            // "> Donkey Kong.ROM ................ 24K"
            char sizebuf[12];
            snprintf(sizebuf, sizeof(sizebuf), "%luK",
                     (unsigned long)((roms.size[idx] + 1023) / 1024));

            int name_room = COLS - 3 - (int)strlen(sizebuf) - 1;
            snprintf(buf, sizeof(buf), "%c %-*.*s %s",
                     sel ? '>' : ' ', name_room, name_room,
                     roms.name[idx], sizebuf);

            draw_text(0, row, buf,
                      sel ? COL_SEL_FG : COL_TEXT,
                      sel ? COL_SEL_BG : COL_BG, false);
        }

        // Scroll position indicator
        char pos[24];
        snprintf(pos, sizeof(pos), "%d / %d", selected + 1, roms.count);
        draw_text(COLS - (int)strlen(pos) - 1, 3, pos, COL_DIM, COL_BG, false);
        draw_text(1, 3, "SELECT GAME CARTRIDGE", COL_ACCENT, COL_BG, false);
    }

    // Footer
    // Footer layout. With SHOW_HID_DEBUG the raw report needs two extra rows:
    //
    //   off              on
    //   ROWS-3  help     ROWS-4  help
    //   ROWS-1  status   ROWS-3  status
    //                    ROWS-2  raw report bytes 0..11
    //                    ROWS-1  raw report bytes 12.., or length and count
    //
    // The list ends at LIST_TOP_ROW + LIST_ROWS - 1 = 24, leaving room for
    // four footer rows without overlapping it.
    fill_dim(0, (ROWS - FOOTER_ROWS) * CHAR_H,
                    FB_WIDTH, CHAR_H * FOOTER_ROWS, COL_BG);
    // Mention USB drive mode only when it is off, since that is the state
    // someone might be puzzled by ("why is my SD card not showing up?").
    draw_text_centered(ROW_HELP,
                       usb_msc_enabled()
                           ? "D-PAD: browse    A / START: load"
                           : "A/START: load   USB drive: BTN1 at boot",
                       COL_DIM, COL_BG, false);

#if SHOW_HID_DEBUG
    // Raw HID report from pad 0, as hex. Invaluable when a controller decodes
    // wrongly: press each direction and button and read off which byte moves.
    {
        uint8_t raw[24];
        int n = usb_host_raw_report(0, raw, sizeof(raw));
        if (n > 0) {
            // Two rows of 12 bytes. The screen is 40 columns and each byte
            // takes 3, so a single row cannot show a long report -- which is
            // exactly the case where the interesting bytes are at the end.
            char hx[64];
            int o = 0;
            for (int i = 0; i < n && i < 12; i++)
                o += snprintf(hx + o, sizeof(hx) - o, "%02X ", raw[i]);
            draw_text_centered(ROWS - 2, hx, COL_DIM, COL_BG, false);

            if (n > 12) {
                o = 0;
                for (int i = 12; i < n; i++)
                    o += snprintf(hx + o, sizeof(hx) - o, "%02X ", raw[i]);
                draw_text_centered(ROWS - 1, hx, COL_DIM, COL_BG, false);
            } else {
                // Decoded bitmask as well as the raw bytes. The raw dump only
                // proves the controller sent something; this proves how
                // hid_app.cpp understood it. These are the MENU_* bits from
                // usb_host.h, not the raw report. Expected values:
                //   UP 0001  DOWN 0002  LEFT 0004  RIGHT 0008
                //   A  0010  B    0020  X    0040  Y     0080
                //   L  0100  R    0200  SELECT 0400  START 0800
                char ln[48];
                snprintf(ln, sizeof(ln), "len %d  btn %04X  rpt %lu",
                         usb_host_report_len(0),
                         (unsigned)(usb_host_raw_buttons(0) |
                                    usb_host_raw_buttons(1)),
                         (unsigned long)usb_host_report_count());
                draw_text_centered(ROWS - 1, ln, COL_DIM, COL_BG, false);
            }
        }
    }
#endif

#if SHOW_BIOS_CRC
    draw_bios_info();
#endif
    if (status) draw_text_centered(ROW_STATUS, status, status_col, COL_BG, false);
}

// ---------------------------------------------------------------------------
// Input: simple edge detection with auto-repeat
// ---------------------------------------------------------------------------
struct Repeat {
    uint16_t prev;
    absolute_time_t next;
    uint16_t held;
};

static bool edge_or_repeat(Repeat *r, uint16_t now, uint16_t mask) {
    bool pressed_now = (now & mask) != 0;
    bool was_pressed = (r->prev & mask) != 0;

    if (pressed_now && !was_pressed) {
        r->next = make_timeout_time_ms(350);
        return true;
    }
    if (pressed_now && was_pressed && time_reached(r->next)) {
        r->next = make_timeout_time_ms(60);
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Main loop
// ---------------------------------------------------------------------------
// Read the menu buttons from whichever device is to hand.
//
// Shared by the boot menu below and the waiting screen. The browser has its
// own copy inline because it also folds in the screen saver's timing.
// The board buttons, debounced.
//
// With an expansion module fitted these pins float rather than sitting high,
// and two reads a few microseconds apart disagree. A single sample therefore
// reports presses that never happened -- and, worse, reports them so often
// that the pin never once reads released. Each pin has to read the same way
// BOARD_BUTTON_STABLE calls running before that reading is believed, which a
// real press (tens of milliseconds) satisfies easily and a floating pin does
// not.
#define BOARD_BUTTON_STABLE  4      // passes a change must persist to count
#define BOARD_ARM_RELEASE   BOARD_ARM_RELEASE_PASSES

static const uint8_t  board_pins[3] = { PIN_BUTTON1, PIN_BUTTON2, PIN_BUTTON3 };
static const uint16_t board_maps[3] = { MENU_START, MENU_DOWN, MENU_A };

struct BoardInput {
    uint8_t agree[3];       // consecutive samples disagreeing with state
    bool    state[3];       // the debounced reading
    uint8_t rest[3];        // consecutive debounced-released passes
    bool    armed[3];       // may report a press at all
};

// One debounced pass over the three board buttons.
static void board_sample(BoardInput *b) {
    for (int i = 0; i < 3; i++) {
        const bool down = !gpio_get(board_pins[i]);
        if (down == b->state[i]) {
            b->agree[i] = 0;
        } else if (++b->agree[i] >= BOARD_BUTTON_STABLE) {
            b->state[i] = down;
            b->agree[i] = 0;
        }
    }
}

// The debounced buttons, with unarmed ones withheld.
//
// A button must first read released for BOARD_ARM_RELEASE consecutive passes
// -- about a fifth of a second -- before it can ever report a press. That one
// rule does two jobs at once, and replaces the entry-baseline mask that stood
// here through three failed attempts:
//
//   the press that opened the screen is swallowed, because Button 1 is still
//   down and has not yet rested, which is what the old mask was for;
//
//   a pin that floats low can never report anything, because it never
//   accumulates a fifth of a second of release -- whereas a baseline taken at
//   entry only caught a pin that happened to read low at that instant, and a
//   pin reading high just then escaped the mask and injected a press moments
//   later. Five simulated float patterns, three of which defeated the
//   baseline, all produce nothing here.
//
// Arming latches: once a button has rested, it stays armed for the life of
// this screen, so rapid tapping is not throttled.
static uint16_t board_input_poll(BoardInput *b) {
    board_sample(b);

    uint16_t now = 0;
    for (int i = 0; i < 3; i++) {
        if (!b->state[i]) {
            if (b->rest[i] < BOARD_ARM_RELEASE && ++b->rest[i] >= BOARD_ARM_RELEASE)
                b->armed[i] = true;
            continue;
        }
        b->rest[i] = 0;
        if (b->armed[i]) now |= board_maps[i];
    }
    return now;
}

// Which buttons are still withheld, for the debug readout.
#if SHOW_BOOT_INPUT_DEBUG
static uint16_t board_unarmed(const BoardInput *b) {
    uint16_t m = 0;
    for (int i = 0; i < 3; i++)
        if (!b->armed[i]) m |= board_maps[i];
    return m;
}
#endif

// Start a screen's board input. No baseline is taken: arming handles both the
// held entry press and a floating pin, so there is nothing to sample here.
static void board_input_begin(BoardInput *b) { *b = BoardInput{}; }

// Both controllers, so either can drive a menu.
static uint16_t pad_buttons(void) {
    return (uint16_t)(usb_host_raw_buttons(0) | usb_host_raw_buttons(1));
}

// Deliberately no unmasked "read every button" helper here.
//
// There was one, and every screen that used it broke the same way: a board pin
// that floats low never reads released, so any loop waiting for release waited
// for ever. Each screen now takes its own BoardInput, which settles the filter
// and masks what was already active. Reading the pins raw is what caused the
// jam, so the function that made it easy is gone rather than documented.

// Controllers, named rather than counted, as on the ROM browser.
static void boot_menu_status(char *st, size_t n) {
    int o = 0;
    for (int i = 0; i < 2; i++) {
        const char *name = usb_host_pad_name(i);
        if (!name) continue;
        o += snprintf(st + o, n - (size_t)o, "%sP%d %s", o ? "  " : "", i + 1, name);
    }
    if (usb_host_keyboard_connected())
        o += snprintf(st + o, n - (size_t)o, "%sKB", o ? "  " : "");
    if (!o) snprintf(st, n, "No controller connected");
}

#if SHOW_BOOT_INPUT_DEBUG
// Raw input state, redrawn every pass rather than only when the frame changes.
//
// The point is to watch numbers move while a button is held, so this has to
// update continuously -- a readout that only refreshes on a redraw would sit
// still exactly when the selection is refusing to move, which is the case it
// exists to explain.
static void boot_menu_input_debug(uint16_t ignore_pad, uint16_t unarmed,
                                  uint16_t brd) {
    char l1[41], l2[41];
    const uint16_t m0 = usb_host_raw_buttons(0);
    const uint16_t m1 = usb_host_raw_buttons(1);

    // brd is the DEBOUNCED board state, passed in rather than sampled again
    // here. Reading the pins a second time was itself misleading: on a pin
    // that floats, this sample and the one the menu acted on disagreed, so the
    // readout contradicted the behaviour it was meant to explain.
    // The report total is taken modulo 100000, and the masks to three hex
    // digits: the count is a running total that can reach ten digits, which
    // would push this line past both the buffer and the 40 columns the screen
    // has. The low digits are the point -- what matters is watching it move.
    // U is the unarmed mask; it was meant to be relabelled from D two builds
    // ago and that edit silently failed to apply.
    snprintf(l1, sizeof(l1), "R%05lu M0 %04X M1 %04X B%03X P%03X U%03X",
             (unsigned long)(usb_host_report_count() % 100000u),
             m0, m1, (unsigned)(brd & 0xFFFu),
             (unsigned)(ignore_pad & 0xFFFu), (unsigned)(unarmed & 0xFFFu));

    uint8_t raw[8];
    const int n = usb_host_raw_report(0, raw, (int)sizeof(raw));
    int o = snprintf(l2, sizeof(l2), "L%d ", usb_host_report_len(0));
    for (int i = 0; i < n && o < (int)sizeof(l2) - 3; i++)
        o += snprintf(l2 + o, sizeof(l2) - (size_t)o, "%02X", raw[i]);

    // Padded to the full width and drawn WITH a background. These lines change
    // length as the counter grows, and draw_text()'s last argument is draw_bg:
    // passing false leaves the previous frame's glyphs in place and each new
    // one lands on top, which is why the first version of this readout came
    // back illegible. The padding only erases because the background is drawn.
    for (size_t i = strlen(l1); i < sizeof(l1) - 1; i++) l1[i] = ' ';
    for (size_t i = strlen(l2); i < sizeof(l2) - 1; i++) l2[i] = ' ';
    l1[sizeof(l1) - 1] = '\0';
    l2[sizeof(l2) - 1] = '\0';

    draw_text(0, ROW_HELP,     l1, COL_DIM, COL_BG, true);
    draw_text(0, ROW_HELP + 1, l2, COL_DIM, COL_BG, true);
}
#endif

static void boot_menu_frame(int sel, const char *const *items, int count) {
    clear_dim(COL_BG);
    draw_logo(LOGO_MENU_X, LOGO_MENU_Y);

    // Build ID in the title band, same place and colour as the browser.
    draw_version_tag();
    draw_text(0, LIST_TOP_ROW - 1, "SELECT OPTION:", COL_ACCENT, COL_BG, false);

    for (int i = 0; i < count; i++) {
        const bool on = (i == sel);
        char line[40];
        snprintf(line, sizeof(line), "%c %d: %s",
                 on ? '>' : ' ', i + 1, items[i]);
        draw_text(0, LIST_TOP_ROW + 1 + i * 2, line,
                  on ? COL_SEL_FG : COL_TEXT,
                  on ? COL_SEL_BG : COL_BG, true);
    }

    char st[48];
    boot_menu_status(st, sizeof(st));
    draw_text_centered(ROW_STATUS, st, COL_ACCENT, COL_BG, false);
}

int menu_boot_options(void) {
    static const char *const items[3] = {
        "Load cartridge",            // BOOT_OPT_LOAD
        "Copy cartridge",            // BOOT_OPT_COPY
        "USB drive mode",            // BOOT_OPT_USB
    };
    int sel = BOOT_OPT_LOAD;         // the default

    // Button 1 is still held from boot -- that is how we got here -- so what
    // is already down when the menu opens must not act on it.
    //
    // Masked one bit at a time rather than all at once, and per source rather
    // than over the two combined.
    //
    // Per bit, because waiting for everything to be released lets one input
    // that never releases hold the whole menu shut. Per source, because the
    // bits collide: the board's Button 2 and a pad's D-pad down are both
    // MENU_DOWN, so a board pin that floats low masks that one bit and takes
    // the controller's down with it. That is exactly what happened with an
    // expansion module fitted -- the pad decoded MENU_DOWN correctly and the
    // menu threw it away. Two masks, one per source, keep a bad pin to itself.
    uint16_t ignore_pad = pad_buttons();
    BoardInput board;
    board_input_begin(&board);      // settles the filter, then masks what is on
    Repeat rpt = { 0, get_absolute_time(), 0 };
    bool need_redraw = true;

#if MENU_SAVER_TIMEOUT_S > 0
    // The same saver as the ROM browser. The logo sits in the same place on
    // both screens, so it fades away and sets off from exactly where it is.
    absolute_time_t last_input  = get_absolute_time();
    absolute_time_t saver_since = last_input;
    bool            saver       = false;
    int             saver_steps = 0;
    bool            saver_begun = false;
#endif

    for (;;) {
        usb_host_task();
        usb_msc_task();

        if (need_redraw) {
            boot_menu_frame(sel, items, 3);
            need_redraw = false;
        }

        // A pad plugged in while this is on screen should appear, so the
        // status is checked each pass and the frame redrawn when it changes.
        {
            static char last_status[48];
            char st[sizeof(last_status)];
            boot_menu_status(st, sizeof(st));
            if (strcmp(st, last_status) != 0) {
                // memcpy of the whole buffer rather than strncpy of one byte
                // less: the two are the same size and snprintf has already
                // terminated st, so this copies the terminator with it.
                // strncpy would stop one short and leave termination depending
                // on the destination having started out zeroed.
                memcpy(last_status, st, sizeof(last_status));
                need_redraw = true;
            }
        }

        const uint16_t pad = pad_buttons();
        const uint16_t brd = board_input_poll(&board);
        ignore_pad &= pad;              // the pad's own mask, per bit
        uint16_t now = (uint16_t)((pad & ~ignore_pad) | brd);
        rpt.prev &= (uint16_t)(now | ~ignore_pad);

#if SHOW_BOOT_INPUT_DEBUG
        // Shows what the hardware reports, not what the menu has decided to
        // act on, with the ignore mask beside it so the two can be compared.
        boot_menu_input_debug(ignore_pad, board_unarmed(&board), brd);
#endif

#if MENU_SAVER_TIMEOUT_S > 0
        {
            const absolute_time_t t = get_absolute_time();
            if (now != 0) {
                last_input = t;
                if (saver) {
                    saver       = false;
                    need_redraw = true;
                    now         = 0;        // the waking press does no more
                    rpt.prev    = 0;
                    ignore_pad  = pad;      // ...until it is released
                    board_input_begin(&board);  // and the board must re-arm
                }
            } else if (!saver &&
                       absolute_time_diff_us(last_input, t) >=
                           (int64_t)MENU_SAVER_TIMEOUT_S * 1000000) {
                saver       = true;
                saver_since = t;
                saver_steps = 0;
                saver_begun = false;
            }

            if (saver) {
                const uint32_t frame = video_frames_rendered();
                while (video_frames_rendered() == frame) {
                    usb_host_task();
                    usb_msc_task();
                    tight_loop_contents();
                }
                const uint32_t since = (uint32_t)
                    (absolute_time_diff_us(saver_since, get_absolute_time()) / 1000);
                const uint32_t fade_ms  = (uint32_t)MENU_SAVER_FADE_MS;
                const uint32_t pause_ms = (uint32_t)MENU_SAVER_PAUSE_MS;

                if (since < fade_ms) {
                    const int want = (int)((uint64_t)since * SAVER_FADE_STEPS
                                           / (fade_ms ? fade_ms : 1u));
                    while (saver_steps < want && saver_steps < SAVER_FADE_STEPS) {
                        saver_steps++;
                        saver_fade_step(saver_steps, LOGO_MENU_X, LOGO_MENU_Y);
                    }
                } else if (since < fade_ms + pause_ms) {
                    if (saver_steps < SAVER_FADE_STEPS) {
                        saver_steps = SAVER_FADE_STEPS;
                        saver_clear_around_logo(LOGO_MENU_X, LOGO_MENU_Y);
                    }
                } else if (!saver_begun) {
                    saver_begun = true;
                    saver_clear_around_logo(LOGO_MENU_X, LOGO_MENU_Y);
                    draw_saver(0, true);
                } else {
                    draw_saver(since - fade_ms - pause_ms, false);
                }
                continue;
            }
        }
#endif

        if (edge_or_repeat(&rpt, now, MENU_UP)) {
            sel = (sel + 2) % 3;
            need_redraw = true;
        }
        if (edge_or_repeat(&rpt, now, MENU_DOWN)) {
            sel = (sel + 1) % 3;
            need_redraw = true;
        }

        const bool choose = ((now & MENU_A)     && !(rpt.prev & MENU_A)) ||
                            ((now & MENU_START) && !(rpt.prev & MENU_START));
        rpt.prev = now;
        if (choose) return sel;

        sleep_ms(5);
    }
}

// The message and its prompt, drawn from scratch. Needed twice: once on
// arrival, and again when a blanked screen is woken.
static void wait_draw(const char *title, const char *l1, const char *l2) {
    menu_message(title, l1, l2, false);
    draw_text_centered(ROW_HELP, "Press any button to continue",
                       COL_DIM, COL_BG, false);
}

void menu_wait_any_input(const char *title, const char *l1, const char *l2,
                         uint32_t blank_after_s) {
    wait_draw(title, l1, l2);

    // Masked input, not raw.
    //
    // This waits for everything to be released before accepting a press, so
    // that the press which got here does not dismiss the message immediately.
    // Read raw, a board pin that floats low never reads released and the wait
    // never ends: this screen sat there for ever with no button able to
    // continue. board_input_begin() settles the filter and masks whatever is
    // already active, which covers both the floating pin and the real press.
    BoardInput board;
    board_input_begin(&board);

    for (;;) {                      // everything released
        usb_host_task();
        usb_msc_task();
        if ((uint16_t)(pad_buttons() | board_input_poll(&board)) == 0) break;
        sleep_ms(5);
    }

    // With blank_after_s set, the screen blanks once that long passes with no
    // input, and the press that wakes it only wakes it -- the same rule the
    // browser's screen saver follows, so a button never both restores the
    // message and dismisses it in one go.
    absolute_time_t last_input = get_absolute_time();
    bool            blanked    = false;

    for (;;) {
        usb_host_task();
        usb_msc_task();
        const uint16_t now = (uint16_t)(pad_buttons() | board_input_poll(&board));

        if (now) {
            if (!blanked) break;                    // dismiss

            wait_draw(title, l1, l2);
            blanked = false;
            while ((uint16_t)(pad_buttons() | board_input_poll(&board)) != 0) {
                usb_host_task();
                usb_msc_task();
                sleep_ms(5);
            }
            last_input = get_absolute_time();
            continue;
        }

        if (blank_after_s && !blanked &&
            absolute_time_diff_us(last_input, get_absolute_time()) >=
                (int64_t)blank_after_s * 1000000) {
            video_clear(COL_BG);
            blanked = true;
        }
        sleep_ms(5);
    }

    // And let go again, so the press is not seen twice.
    while ((uint16_t)(pad_buttons() | board_input_poll(&board)) != 0) {
        usb_host_task();
        usb_msc_task();
        sleep_ms(5);
    }
}

bool menu_select_rom(char *out_path, size_t out_len) {
#if MENU_SAVER_TIMEOUT_S > 0
    // Screen saver state. last_input is bumped by any pad or board button
    // activity; saver_since marks when the bouncing started, so the animation
    // begins from the top-left corner every time rather than mid-flight. The
    // redraw is paced by the vertical blank, so no frame timer is needed.
    absolute_time_t last_input  = get_absolute_time();
    absolute_time_t saver_since = last_input;
    bool            saver       = false;
    int             saver_steps = 0;      // fade steps applied so far
    bool            saver_begun = false;  // has the bounce started?
#endif

    // Ignore input until every button is released.
    //
    // Starts TRUE, so anything already held when the menu opens is ignored
    // rather than acted on. That covers pressing a button to skip the title
    // sequence, which otherwise arrives here as a fresh press and launches
    // whatever the cursor happens to be sitting on. It also covers the screen
    // saver being dismissed, and a button still held from leaving a game.
    //
    // Costs nothing in the normal case: with nothing held, the first pass
    // clears it immediately.
    //
    // Declared outside the screen-saver guard above because it is used
    // unconditionally further down -- inside it, this would not compile with
    // MENU_SAVER_TIMEOUT_S set to 0.
    // 0xFFFF, not a flag: the first pass ANDs it with what the pad actually
    // has held, which leaves exactly those bits masked, and each clears as it
    // releases. With nothing held the first pass clears it entirely.
    //
    // The board buttons carry their own mask inside BoardInput, settled and
    // taken below, because their pins need debouncing first -- see
    // board_input_begin(). Keeping the two apart is what stops a floating
    // board pin from disabling the pad's D-pad in the same direction.
    uint16_t swallow_pad = 0xFFFF;
    BoardInput board;
    board_input_begin(&board);

    // Remembered across calls, so returning from a game with Button 1 lands on
    // the cartridge you were just playing rather than the top of the list.
    // Clamped because the list is rescanned each time and may have shrunk.
    static int selected = 0;
    static int scroll   = 0;
    if (selected >= roms.count) selected = roms.count > 0 ? roms.count - 1 : 0;
    if (scroll > selected)      scroll   = selected;
    if (selected >= scroll + LIST_ROWS) scroll = selected - LIST_ROWS + 1;
    if (scroll < 0)             scroll   = 0;

#if TITLE_SEQUENCE
    // Fade the menu up if the title sequence asked for it. Each step redraws
    // the whole frame at a higher brightness -- the screen cannot be scaled up
    // from black, so it has to be re-rendered.
    if (s_menu_fade_in) {
        s_menu_fade_in = false;
        const uint32_t fade_ms = TITLE_MENU_FADE_MS;
        const absolute_time_t f0 = get_absolute_time();
        for (;;) {
            const uint32_t el = (uint32_t)
                (absolute_time_diff_us(f0, get_absolute_time()) / 1000);
            if (el >= fade_ms) break;
            s_dim = (uint8_t)(el * 16 / (fade_ms ? fade_ms : 1));
            draw_frame(selected, scroll, nullptr, COL_DIM);
            const uint32_t f = video_frames_rendered();
            while (video_frames_rendered() == f) {
                usb_host_task();
                usb_msc_task();
                tight_loop_contents();
            }
            // Let a press during the fade finish it immediately.
            if ((usb_host_raw_buttons(0) | usb_host_raw_buttons(1)) != 0)
                break;
        }
        s_dim = 16;
    }
#endif
    Repeat rpt = { 0, get_absolute_time(), 0 };

    const char *status = nullptr;
    uint16_t status_col = COL_DIM;
    bool need_redraw = true;
    bool was_mounted = false;

    // Slow LED heartbeat, toggled from this loop. If the LED stops changing,
    // core 0 is wedged; if it keeps ticking while the screen is blank, the
    // fault is in video rather than in this loop. Those need different fixes
    // and are otherwise indistinguishable.
    absolute_time_t next_beat = make_timeout_time_ms(500);
    absolute_time_t next_frame_redraw = make_timeout_time_ms(1000);
#if SHOW_HID_DEBUG
    absolute_time_t next_hid_refresh = make_timeout_time_ms(120);
#endif
    bool beat = false;

    for (;;) {
#if !USB_HOST_ON_CORE1
        usb_host_task();
#endif
        usb_msc_task();

#if SHOW_HID_DEBUG
        // Repaint periodically so the raw HID dump is live. Without this the
        // screen only redraws when the selection moves, so buttons that do not
        // move the cursor -- A, B, X, Y, the shoulders, Select, Start -- look
        // like they change nothing, when the display is simply stale. That
        // cost me a debugging round, hence the comment.
        if (usb_host_pad_count() > 0 && time_reached(next_hid_refresh)) {
            next_hid_refresh = make_timeout_time_ms(120);
            need_redraw = true;
        }
#endif

        // Repaint when the USB picture changes, so a controller plugged in --
        // or enumerating a moment after the menu is first drawn -- is reported
        // immediately rather than at the next cursor movement.
        //
        // Event-driven rather than on a timer: the counts only move when a
        // device actually arrives or leaves, so this costs one comparison per
        // pass and repaints exactly when there is something new to say.
        {
            static int  last_pads = -1, last_dev = -1, last_hid = -1;
            static int  last_step = -1, last_kb = -1;
            const int   now_pads = usb_host_pad_count();
            const int   now_dev  = usb_host_dev_seen();
            const int   now_hid  = usb_host_hid_seen();
            const int   now_step = usb_host_init_step();
            const int   now_kb   = usb_host_keyboard_connected() ? 1 : 0;
            if (now_pads != last_pads || now_dev != last_dev ||
                now_hid  != last_hid  || now_step != last_step ||
                now_kb   != last_kb) {
                last_pads = now_pads;
                last_dev  = now_dev;
                last_hid  = now_hid;
                last_step = now_step;
                last_kb   = now_kb;
                need_redraw = true;
            }
        }

        if (time_reached(next_beat)) {
            beat = !beat;
            gpio_put(PIN_LED, beat ? 0 : 1);
            next_beat = make_timeout_time_ms(500);
        }

        // While a PC has the SD card mounted, block browsing so the two sides
        // never write the FAT at once.
        bool mounted = usb_msc_host_connected();
        if (mounted != was_mounted) {
            was_mounted = mounted;
            need_redraw = true;
        }
        if (mounted) {
#if MENU_SAVER_TIMEOUT_S > 0
            // The drive screen is its own display; hold the saver off, and do
            // not let the idle time accumulate while it is showing.
            last_input = get_absolute_time();
            saver = false;
#endif
            if (need_redraw) {
                video_clear(COL_BG);
                video_fill_rect(0, 0, FB_WIDTH, CHAR_H * 2, COL_TITLE_BG);
                draw_text_centered(0, "USB DRIVE MODE", COL_TITLE_FG, COL_TITLE_BG, false);
                draw_text_centered(11, "SD card is mounted on your computer.", COL_TEXT, COL_BG, false);
                draw_text_centered(13, "Copy .ROM files into /coleco,", COL_DIM, COL_BG, false);
                draw_text_centered(14, "then eject the drive to continue.", COL_DIM, COL_BG, false);
                need_redraw = false;
                next_frame_redraw = make_timeout_time_ms(1000);
            }
            // Repaint once a second. A framebuffer that is still being drawn
            // into but shows nothing means the scanout stopped, not the loop.
            if (time_reached(next_frame_redraw)) {
                need_redraw = true;
                next_frame_redraw = make_timeout_time_ms(1000);
            }
            // Do not spin flat out: every iteration calls into the SD driver
            // on behalf of the host, and starving everything else achieves
            // nothing here.
            sleep_ms(2);
            continue;
        }

        if (usb_msc_media_dirty()) {
            // Before the rescan: the loader may need to reload the BIOS, and
            // a ROM list drawn from a card whose BIOS has just changed should
            // not appear first with stale details beneath it.
            if (media_changed_cb) media_changed_cb();
            menu_scan_roms();
            if (selected >= roms.count) selected = roms.count ? roms.count - 1 : 0;
            need_redraw = true;
        }

        // Combine both controllers so either can drive the menu, and the board
        // buttons too, in case no pad is plugged in yet. Kept apart until the
        // masks below have been applied: the two sources share bit values, so
        // a board pin that floats low would otherwise disable the pad's D-pad
        // in the same direction.
        const uint16_t pad = (uint16_t)(usb_host_raw_buttons(0) |
                                        usb_host_raw_buttons(1));
        const uint16_t brd = (uint16_t)(board_input_poll(&board) &
                                        (MENU_DOWN | MENU_A));
        uint16_t now = (uint16_t)(pad | brd);

#if MENU_SAVER_TIMEOUT_S > 0
        {
            const absolute_time_t t = get_absolute_time();

            // Button 1 is not part of `now` -- it is read separately below --
            // but it must still count as activity, or the saver could not be
            // woken by it and the hold-to-exit would be unreachable while it
            // was running.
            const bool b1 = !gpio_get(PIN_BUTTON1);

            if (now != 0 || b1) {
                last_input = t;
                if (saver) {
                    saver       = false;
                    need_redraw = true;
                    if (now != 0) {
                        // Woken by the pad or Button 2/3: ignore that input
                        // until it is released, so it does not also move the
                        // cursor or load a game.
                        //
                        // Setting rpt.prev alone is not enough. That blocks
                        // the press EDGE, but rpt.next is still at whatever
                        // value it held minutes ago, so edge_or_repeat() takes
                        // its auto-repeat branch on the very next pass and
                        // again 60 ms later -- which moved the cursor two
                        // places on a single press.
                        swallow_pad = 0xFFFF;
                        board_input_begin(&board);  // board must re-arm too
                        continue;
                    }
                    // Woken by Button 1: fall through, so a press that is held
                    // goes on to count towards leaving ColecoJam.
                }
            } else if (!saver &&
                       absolute_time_diff_us(last_input, t) >=
                           (int64_t)MENU_SAVER_TIMEOUT_S * 1000000) {
                saver       = true;
                saver_since = t;
                saver_steps = 0;
                saver_begun = false;
                // Nothing is drawn yet: the menu stays on screen and the fade
                // below takes it away.
            }

            if (saver) {
                // Wait for the vertical blank, then draw. There is one
                // framebuffer and the display scans it continuously, so
                // starting the update just after a frame ends gives the whole
                // frame period to finish it, and the update rate is locked to
                // the refresh instead of beating against it.
                //
                // Polled rather than video_wait_vsync(), so the USB stacks
                // keep being serviced while we wait. Blocking for a whole
                // frame would drop tuh_task() from the loop's usual rate to
                // 60 Hz for as long as the saver runs, and a host stack that
                // is serviced sparsely is the likeliest way to lose a
                // controller.
                {
                    const uint32_t frame = video_frames_rendered();
                    while (video_frames_rendered() == frame) {
                        usb_host_task();
                        usb_msc_task();
                        tight_loop_contents();
                    }
                }

                const uint32_t since = (uint32_t)
                    (absolute_time_diff_us(saver_since, get_absolute_time())
                     / 1000);

                // Three stages: fade the menu away around the logo, hold
                // everything still, then start the logo moving.
                //
                // Through local constants rather than the macros directly, so
                // setting either to 0 to skip a stage does not produce a
                // "comparison of unsigned expression is always false" warning.
                const uint32_t fade_ms  = (uint32_t)MENU_SAVER_FADE_MS;
                const uint32_t pause_ms = (uint32_t)MENU_SAVER_PAUSE_MS;

                if (since < fade_ms) {
                    // Catch up to the step this moment calls for, so the fade
                    // takes the configured time whatever the frame rate does.
                    const int want = (int)((uint64_t)since * SAVER_FADE_STEPS
                                           / (fade_ms ? fade_ms : 1u));
                    while (saver_steps < want && saver_steps < SAVER_FADE_STEPS) {
                        saver_steps++;
                        saver_fade_step(saver_steps, LOGO_MENU_X, LOGO_MENU_Y);
                    }
                } else if (since < fade_ms + pause_ms) {
                    if (saver_steps < SAVER_FADE_STEPS) {
                        // Finish the fade exactly, then hold. Integer rounding
                        // can leave a pixel just above zero, so this paints the
                        // remainder out rather than trusting the arithmetic.
                        saver_steps = SAVER_FADE_STEPS;
                        saver_clear_around_logo(LOGO_MENU_X, LOGO_MENU_Y);
                    }
                } else {
                    // Bounce. Time is measured from the end of the pause, so
                    // the logo sets off from where the menu drew it.
                    if (!saver_begun) {
                        saver_begun = true;
                        saver_clear_around_logo(LOGO_MENU_X, LOGO_MENU_Y);
                        draw_saver(0, true);
                    } else {
                        draw_saver(since - fade_ms - pause_ms, false);
                    }
                }
                continue;
            }
        }
#endif

        // Drop input that was already held, one bit at a time.
        // Placed after the saver block so a held button still counts as
        // activity there and cannot let the saver restart underneath it.
        //
        // Per-bit and per-source for the same reasons as the boot menu:
        // waiting for everything to be released lets one input that never
        // releases hold the list shut, and masking the two sources together
        // lets a board pin that floats low disable the pad's D-pad in the
        // same direction. This screen is reachable with a module fitted.
        swallow_pad &= pad;
        if (swallow_pad) {
            now = (uint16_t)((pad & ~swallow_pad) | brd);
            rpt.prev &= (uint16_t)(now | ~swallow_pad);
        }

        // Button 1 HELD for a second: leave ColecoJam altogether. Returns false,
        // and main() hands off to coleco_exit() -- the pico-bootLoader picker
        // when we were launched from it, otherwise the UF2 bootloader.
        //
        // This lives here rather than in the emulator because a PRESS of
        // Button 1 during a game now means "back to this menu". Measured from
        // the start of each press, so a press left over from leaving a game
        // (main waits for release first anyway) can never count towards it.
        {
            static absolute_time_t b1_down;
            static bool            b1_held = false;
            if (!gpio_get(PIN_BUTTON1)) {
                if (!b1_held) { b1_held = true; b1_down = get_absolute_time(); }
                else if (absolute_time_diff_us(b1_down, get_absolute_time())
                         >= 1000000) {
                    b1_held = false;
                    return false;
                }
            } else {
                b1_held = false;
            }
        }

        if (roms.count > 0) {
            if (edge_or_repeat(&rpt, now, MENU_UP)) {
                if (--selected < 0) selected = roms.count - 1;
                need_redraw = true;
            }
            if (edge_or_repeat(&rpt, now, MENU_DOWN)) {
                if (++selected >= roms.count) selected = 0;
                need_redraw = true;
            }
            if (edge_or_repeat(&rpt, now, MENU_LEFT)) {
                selected -= LIST_ROWS;
                if (selected < 0) selected = 0;
                need_redraw = true;
            }
            if (edge_or_repeat(&rpt, now, MENU_RIGHT)) {
                selected += LIST_ROWS;
                if (selected >= roms.count) selected = roms.count - 1;
                need_redraw = true;
            }

            // Edge-detect A and START separately. Testing them as one mask
            // means that if either bit is already set in prev, the other
            // button's press edge is swallowed -- and MENU_A is also driven by
            // board Button 3, so a low reading on GPIO5 would permanently
            // block START.
            const bool a_edge     = (now & MENU_A)     && !(rpt.prev & MENU_A);
            const bool start_edge = (now & MENU_START) && !(rpt.prev & MENU_START);

            if (a_edge || start_edge) {
                snprintf(out_path, out_len, "%s/%s", COLECO_DIR, roms.name[selected]);
                rpt.prev = now;
                return true;
            }
        }

        rpt.prev = now;

        // Keep the highlighted entry inside the visible window.
        if (selected < scroll) { scroll = selected; need_redraw = true; }
        if (selected >= scroll + LIST_ROWS) {
            scroll = selected - LIST_ROWS + 1;
            need_redraw = true;
        }

        if (need_redraw) {
            int pads = usb_host_pad_count();
            int hid  = usb_host_hid_seen();
            int dev  = usb_host_dev_seen();
            // All three are unused when SHOW_CART_DEBUG replaces this line.
            (void)pads; (void)hid; (void)dev;
            static char st[64];
#if SHOW_CART_DEBUG
            // Cartridge probe first, and regardless of controllers: the two
            // bytes seen through each of the four chip selects.
            {
                uint8_t cb[8];
                int n = cart_probe_bytes(cb, sizeof(cb));
                if (n > 0) {
                    int o = snprintf(st, sizeof(st), "cs");
                    for (int i = 0; i < n && o < (int)sizeof(st) - 4; i++)
                        o += snprintf(st + o, sizeof(st) - o, " %02X", cb[i]);
                    status_col = cart_header_bank() >= 0 ? COL_ACCENT : COL_ERROR;
                } else {
                    snprintf(st, sizeof(st), "cart: not probed");
                    status_col = COL_ERROR;
                }
            }
#else
            const bool kb = usb_host_keyboard_connected();

            if (pads > 0 || kb) {

#if SHOW_HID_DEBUG
                // Audio plumbing state, kept behind the debug switch:
                //   fl  DAC flag register; 99 = DACs and HP drivers running
                //   r   page 1 0x23, output mixer routing
                //   v   page 1 0x24, analog volume; bit 7 connects the path
                //   b   buffers handed to the I2S DMA
                snprintf(st, sizeof(st), "%dp fl%02X r%02X v%02X b%lu",
                         pads,
                         audio_codec_flags(),
                         audio_route_reg(),
                         audio_hpvol_reg(),
                         (unsigned long)audio_buffers_sent());
#else
                // Name what is actually attached rather than just counting it.
                // hid_app.cpp recognises most pads by VID/PID ("DS4", "X360",
                // "MSNES", ...) and leaves "??" for the ones it does not, which
                // is the difference between "my pad is unsupported" and "my pad
                // is not plugged in".
                {
                    int o = 0;
                    for (int i = 0; i < 2; i++) {
                        const char *n = usb_host_pad_name(i);
                        if (!n) continue;
                        o += snprintf(st + o, sizeof(st) - o, "%sP%d %s",
                                      o ? "  " : "", i + 1, n);
                    }
                    if (kb)
                        o += snprintf(st + o, sizeof(st) - o, "%sKB",
                                      o ? "  " : "");
                    if (!o)
                        snprintf(st, sizeof(st), "%d controller%s connected",
                                 pads, pads == 1 ? "" : "s");
                }
#endif
                status_col = COL_ACCENT;
            } else if (!usb_host_init_done()) {
                // usb_host_init() never returned. The step number says which
                // call on core 1 blocked -- see usb_host.h for the mapping.
                snprintf(st, sizeof(st), "USB host init stuck at step %d of 7",
                         usb_host_init_step());
                status_col = COL_ERROR;
            } else {
                // Report the raw counts. dev counts everything including the
                // CH334F hub, so dev=0 means a dead bus (power or PIO-USB),
                // while dev>0 hid=0 means the hub is up but the pad is not.
                snprintf(st, sizeof(st), "USB: %d device%s, %d HID, 0 pads, no KB",
                         dev, dev == 1 ? "" : "s", hid);
                status_col = COL_ERROR;
            }
#endif
            status = st;

            draw_frame(selected, scroll, status, status_col);
            need_redraw = false;
        }

        sleep_ms(5);
    }
}

// ---------------------------------------------------------------------------
// Simple full-screen message, used for boot progress and fatal errors
// ---------------------------------------------------------------------------
// A 16x16 disk, bottom right.
//
// The ColecoVision picture is 256x192 centred in a 320x240 frame, so it ends
// at y 215 and the icon at y 220 sits in the border. The emulator redraws only
// the picture, so this stays put until it is erased rather than being wiped
// the next frame.
#define SAVE_ICON_SIZE 16
#define SAVE_ICON_X    (FB_WIDTH  - SAVE_ICON_SIZE - 4)
#define SAVE_ICON_Y    (FB_HEIGHT - SAVE_ICON_SIZE - 4)

void menu_save_icon(bool on) {
    // The border sits OUTSIDE the 16x16 disk, so the whole thing occupies
    // 18x18 and the erase has to cover that, not just the disk.
    const int bx = SAVE_ICON_X - 1, by = SAVE_ICON_Y - 1;
    const int bsize = SAVE_ICON_SIZE + 2;

    if (!on) {
        video_fill_rect(bx, by, bsize, bsize, RGB565(0, 0, 0));
        return;
    }

    const uint16_t frame = RGB565( 45, 105, 180);   // medium blue
    const uint16_t body  = RGB565(120, 200, 255);   // light blue
    const uint16_t dark  = RGB565( 40,  90, 140);
    const uint16_t label = RGB565(235, 245, 255);

    const int x = SAVE_ICON_X, y = SAVE_ICON_Y;

    // Start from black so the cut corner is background, not a blue triangle.
    video_fill_rect(bx, by, bsize, bsize, RGB565(0, 0, 0));

    // The disk, with its top-right corner cut away: the first four rows are
    // 12, 13, 14 and 15 wide, and the rest full width.
    for (int j = 0; j < 16; j++) {
        const int w = (j >= 4) ? 16 : (12 + j);
        video_fill_rect(x, y + j, w, 1, body);
    }

    // The outline follows that shape rather than boxing it in: three straight
    // sides, a right side that only starts below the cut, and a staircase
    // along the diagonal.
    video_fill_rect(bx,      by,      13,  1, frame);   // top, as far as the cut
    video_fill_rect(bx,      by,       1, 18, frame);   // left
    video_fill_rect(bx,      by + 17, 18,  1, frame);   // bottom
    video_fill_rect(bx + 17, by +  5,  1, 13, frame);   // right, below the cut
    for (int j = 0; j < 4; j++)
        video_fill_rect(x + 12 + j, y + j, 1, 1, frame);

    video_fill_rect(x + 4, y + 1, 8, 6, dark);      // shutter
    video_fill_rect(x + 9, y + 2, 2, 4, body);      // its slot
    video_fill_rect(x + 3, y + 9, 10, 6, label);    // paper label
    video_fill_rect(x + 4, y + 11, 8, 1, dark);     // two written lines
    video_fill_rect(x + 4, y + 13, 6, 1, dark);
}

void menu_message(const char *title, const char *line1, const char *line2,
                  bool is_error) {
    video_clear(COL_BG);
    video_fill_rect(0, 0, FB_WIDTH, CHAR_H * 2, is_error ? COL_ERROR : COL_TITLE_BG);
    draw_text_centered(0, title, COL_TITLE_FG, COL_BG, false);
    if (line1) draw_text_centered(13, line1, COL_TEXT, COL_BG, false);
    if (line2) draw_text_centered(15, line2, COL_DIM,  COL_BG, false);
}

// ---------------------------------------------------------------------------
// Debug overlay
// ---------------------------------------------------------------------------
// The emulated image is 256x192 centred in a 320x240 framebuffer, leaving a
// 32-pixel side border and 24 pixels top and bottom. Rows 27-29 are entirely
// outside the picture, so text there costs the game nothing.
void menu_debug_line(int row, const char *text) {
    if (row < 0 || row >= ROWS) return;
    video_fill_rect(0, row * CHAR_H, FB_WIDTH, CHAR_H, RGB565(0, 0, 0));
    draw_text(0, row, text, COL_DIM, COL_BG, false);
}
