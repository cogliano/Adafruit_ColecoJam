// config.h -- Adafruit Fruit Jam (RP2350B) board configuration
//
// Pin assignments below come from the official Fruit Jam pinout page:
// https://learn.adafruit.com/adafruit-fruit-jam/pinout
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// ---------------------------------------------------------------------------
// USB CLOCK TEST MODE -- diagnostic only, video will not work.
//
// Set to 1 to run the most reference-like configuration possible: clk_sys at
// 120 MHz (the value the known-working PIO-USB examples use), pll_usb left
// alone at its stock 48 MHz, and no HSTX clock set up at all. Video is forced
// off because there is no 126 MHz source in this mode.
//
// This answers one question: does PIO-USB work on this board with this code
// once our unusual three-PLL clock tree is out of the picture? If the host
// still hangs here, the clock tree was never the problem.
//
// Defined first because the clock settings below depend on it.
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// Which video driver to build.
//
//   VIDEO_DRIVER_HSTX      the built-in DVI driver in video_hstx.cpp. Video
//                          only; sound must go to the codec.
//   VIDEO_DRIVER_PICO_HDMI the pico_hdmi library, which adds HDMI data islands
//                          and therefore sound over the same cable.
//
// pico_hdmi owns core 1 and derives clk_hstx as clk_sys / PICO_HDMI_HSTX_CLK_DIV,
// so clk_sys must be 126 MHz times that divider -- see the clock block above.
// ---------------------------------------------------------------------------
#define VIDEO_DRIVER_HSTX       0
#define VIDEO_DRIVER_PICO_HDMI  1

// NOTE: if you change this, change VIDEO_DRIVER_IS_PICO_HDMI in CMakeLists.txt
// to match. CMake cannot read this header, and it needs to know: the library
// driver requires the image to run from RAM rather than XIP.
#define VIDEO_DRIVER            VIDEO_DRIVER_PICO_HDMI

#define USB_CLOCK_TEST_MODE 0

// ---------------------------------------------------------------------------
// Clocks
// ---------------------------------------------------------------------------
// 252 MHz gives an exact 126 MHz HSTX clock (252/2), which is 5x the 25.2 MHz
// pixel clock of 640x480p60 -- so DVI comes out at a true 60 Hz that every
// monitor accepts. It also leaves ~70x realtime headroom over the 3.58 MHz Z80.
// Clocks.
//
// clk_sys MUST be an integer multiple of 12 MHz: Pico-PIO-USB derives its USB
// bit timing by dividing clk_sys, and a non-integer ratio produces invalid USB
// signalling that takes the shared TinyUSB stack down with it.
//
// The rest depends on which video driver is built:
//
//   VIDEO_DRIVER_PICO_HDMI
//     The library sets clk_hstx = clk_sys / PICO_HDMI_HSTX_CLK_DIV, an integer
//     divide, and 640x480p60 needs 126 MHz. Divider 2 gives clk_sys = 252 MHz,
//     which is 21 x 12 -- so HDMI and PIO-USB agree on one PLL and pll_usb is
//     left alone at its stock 48 MHz for the USB device.
//
//   VIDEO_DRIVER_HSTX
//     Our own driver can source clk_hstx from anywhere, so clk_sys runs at
//     240 MHz for PIO-USB and clk_hstx comes from a retuned pll_usb. That
//     needs clk_usb re-sourced onto pll_sys first -- see setup_clocks().
#if VIDEO_DRIVER == VIDEO_DRIVER_PICO_HDMI
  #define CV_SYS_CLK_KHZ    252000
  // NOTE: the matching divider is NOT set here. pico_hdmi reads it as a CMake
  // cache variable (PICO_HDMI_HSTX_CLK_DIV) and never includes this file, so
  // defining it here has no effect whatsoever. See CMakeLists.txt.
#else
  #define CV_SYS_CLK_KHZ    240000
#endif

#define HSTX_CLK_HZ         126000000

// pll_usb retune target, used only by VIDEO_DRIVER_HSTX:
// VCO 1512 MHz / (6 x 2) = 126 MHz. Prefixed CV_ because PLL_USB_POSTDIV1/2
// and PLL_USB_VCO_FREQ_HZ are SDK-owned names.
#define CV_PLL_USB_VCO_HZ   1512000000
#define CV_PLL_USB_POSTDIV1 6
#define CV_PLL_USB_POSTDIV2 2

// ---------------------------------------------------------------------------
// DVI / HSTX  (GPIO12-19, fixed by the HSTX peripheral)
// ---------------------------------------------------------------------------
#define PIN_HSTX_CK_N       12
#define PIN_HSTX_CK_P       13
#define PIN_HSTX_D0_N       14
#define PIN_HSTX_D0_P       15
#define PIN_HSTX_D1_N       16
#define PIN_HSTX_D1_P       17
#define PIN_HSTX_D2_N       18
#define PIN_HSTX_D2_P       19

// ---------------------------------------------------------------------------
// Display geometry
// ---------------------------------------------------------------------------
#define FB_WIDTH            320
#define FB_HEIGHT           240
#define DVI_WIDTH           640         // pixel-doubled on the wire
#define DVI_HEIGHT          480

// The ColecoVision's 256x192 image centred inside 320x240.
#define CV_ORIGIN_X         ((FB_WIDTH  - 256) / 2)    // 32
#define CV_ORIGIN_Y         ((FB_HEIGHT - 192) / 2)    // 24

// ---------------------------------------------------------------------------
// MicroSD (SPI0)
// ---------------------------------------------------------------------------
#define PIN_SD_SCK          34
#define PIN_SD_MOSI         35
#define PIN_SD_MISO         36
#define PIN_SD_CS           39
#define SD_SPI_PORT         spi0
#define SD_BAUD_INIT        400000      // <=400 kHz during card init
#define SD_BAUD_FAST        20000000

// Card detect, confirmed from the SDK board header
// (ADAFRUIT_FRUIT_JAM_SD_CARD_DETECT_PIN). Not currently used by the driver,
// but correct here for anyone who wants it.
#define PIN_SD_CARD_DETECT  33

// ---------------------------------------------------------------------------
// Audio: TLV320DAC3100 over I2S, configured over I2C0
// ---------------------------------------------------------------------------
#define PIN_I2S_DATA        24
#define PIN_I2S_MCLK        25
#define PIN_I2S_BCLK        26
#define PIN_I2S_WS          27
#define PIN_I2S_IRQ         23
#define PIN_PERIPH_RESET    22          // shared with the ESP32-C6

#define PIN_I2C_SDA         20
#define PIN_I2C_SCL         21
#define I2C_PORT            i2c0
#define I2C_BAUD            100000
#define TLV320_I2C_ADDR     0x18

#define AUDIO_SAMPLE_RATE   44100
#define AUDIO_BUF_SAMPLES   512         // per DMA half-buffer

// ---------------------------------------------------------------------------
// USB host (PIO-USB on the CH334F hub's upstream port)
// ---------------------------------------------------------------------------
#define PIN_USB_HOST_DP     1
#define PIN_USB_HOST_DM     2           // must be DP+1 for pico-pio-usb
#define PIN_USB_HOST_5V_EN  11

// Polarity of the USB-A power enable. The board header names the pin but not
// its sense, so this is an assumption. If the status line reports 0 devices
// with a controller plugged in, try flipping this to 0 -- with the wrong
// polarity the ports are simply unpowered and nothing can ever enumerate.
#define USB_HOST_5V_ACTIVE_HIGH 1

// ---------------------------------------------------------------------------
// Buttons / LEDs
// ---------------------------------------------------------------------------
#define PIN_BUTTON1         0           // also BOOTSEL
#define PIN_BUTTON2         4
#define PIN_BUTTON3         5
#define PIN_NEOPIXEL        32
#define PIN_LED             29          // active LOW (anode tied to 3V3)

// ---------------------------------------------------------------------------
// SD card layout
// ---------------------------------------------------------------------------
#define COLECO_DIR          "coleco"
#define COLECO_BIOS_FILE    "coleco/COLECO.BIN"

// An alternate BIOS, tried first when it exists. The standard name above is
// used whenever this file is absent, so dropping COLECOJAM.BIN on the card is
// all it takes to switch, and deleting it is all it takes to switch back.
#define COLECO_BIOS_ALT     "coleco/COLECOJAM.BIN"

// Show the loaded BIOS file and its CRC32 in the menu footer.
//
// Both BIOS names load silently, so without this there is nothing on screen
// saying which one is in use, or that it is the file you meant. It sits on the
// one row of the footer that is otherwise blank, between the help line and the
// controller line.
#define SHOW_BIOS_CRC       1
#define ROM_EXTENSION       ".ROM"
#define MAX_ROM_ENTRIES     512
#define MAX_FILENAME_LEN    64

// ---------------------------------------------------------------------------
// Cartridge reader shield
// ---------------------------------------------------------------------------
// Set to 0 to compile the shield support out entirely.
// ---------------------------------------------------------------------------
// Super Game Module.
//
// Adds 32 KB of RAM (8 KB over the BIOS at 0x0000, 24 KB at 0x2000-0x7FFF) and
// an AY-3-8910 sound chip. Standard cartridges are unaffected: the extra RAM
// stays switched out until a game asks for it, and the AY stays silent until
// one writes to it.
//
// The 32 KB is statically allocated. This used to rule out the title chime,
// but cartridges now load into PSRAM instead of a 32 KB SRAM buffer, and that
// 32 KB covers both.
// ---------------------------------------------------------------------------
#define ENABLE_SGM          1

// ---------------------------------------------------------------------------
// MegaCart bank switching, for cartridges larger than 32 KB.
//
// The ROM is held in the board's 8 MB PSRAM, not SRAM -- a MegaCart runs to
// 1 MB and there is nowhere near that spare. Only core 0 reads it, and core 1's
// video code and framebuffer are both in SRAM, so the HDMI timing is
// unaffected.
//
// Standard cartridges are untouched: they stay in the 32 KB SRAM buffer and
// never go near PSRAM, so this costs nothing when it is not used.
// ---------------------------------------------------------------------------
#define ENABLE_MEGACART     1

// Opcode Super Game Cartridge mapper, as used by Time Pilot, Gradius, Penguin
// Adventure, Pacman DX and DK Jr. Arcade.
//
// Four independent 8 KB windows whose bank registers are WRITTEN at
// 0xFFFC-0xFFFF, plus 1 KB of EEPROM on the cartridge. Nothing in such a ROM
// declares the mapper, so it is recognised by CRC32 from the table in
// src/emu/game_db.h -- which means only the listed ROMs get it.
//
// ROM files only. Because the bank number arrives on the data bus, the
// cartridge shield cannot drive these carts: it reads the data bus and never
// drives it, so no sequence of addresses will switch a bank.
#define ENABLE_OCM          1

// ---------------------------------------------------------------------------
// Activision PCB cartridges, which carry a serial EEPROM for saved scores.
//
// A different mapper from MegaCart, and 64 KB ROMs come in both kinds. They
// are told apart by where the cartridge header sits: bank 0 is fixed at
// 0x8000 on an Activision PCB, so its header is at offset 0, while a
// MegaCart's is at the start of its last bank.
//
//   0x8000-0xBFFF   bank 0, fixed        write 0xFFC0 / 0xFFD0  SCL low / high
//   0xC000-0xFFFF   switchable bank      write 0xFFE0 / 0xFFF0  SDA low / high
//   write 0xFF90/0xFFA0/0xFFB0           read  0xFF80           SDA line
//     select bank 1 / 2 / 3
//
// Mapping documented by kevtris:
// https://forums.atariage.com/topic/327053-activision-pcb-bank-switching-and-eeprom/
//
// EEPROM contents are kept in a file beside the ROM with a .sav extension.
// SD-loaded games only: a cartridge in the shield has its own real EEPROM, and
// writing a save file for it would be writing down the wrong chip's contents.
// ---------------------------------------------------------------------------
#define ENABLE_ACTIVISION   1

// Which chip a game is assumed to have. Black Onyx uses a small one, Boxxle a
// 24C256. An existing .sav file overrides this, so changing it once per game
// is enough. EEPROM_24C08_BYTES or EEPROM_24C256_BYTES.
#define EEPROM_DEFAULT_BYTES  EEPROM_24C256_BYTES

// How long the disk icon stays on screen after the EEPROM is written.
#define EEPROM_ICON_MS        250

// Size of the PSRAM cartridge buffer, and so the largest cartridge accepted.
// 1 MB is the MegaCart format's maximum. Every cartridge lives here, not just
// bank-switched ones, which is what freed the SRAM the title chime needs.
#define MEGACART_MAX_BYTES  (1024u * 1024u)

// Show what the loader made of a cartridge before starting it: size, where it
// was put, how many banks, which bank boots and the header bytes it found.
// Held on screen for CART_INFO_MS so it can be read without a serial console.
#define SHOW_CART_INFO      0
#define CART_INFO_MS        3000

// The same report, for a cartridge read off the shield rather than a ROM file.
//
// The shield path used to start the game with nothing on screen between the
// read and the first frame, so a cartridge that read wrongly was
// indistinguishable from one the emulator could not run: both are a blank
// screen. This shows the length, the bank count, the per-chip-select map and
// the header bytes of the first and last bank before cv_load_rom() sees them.
#define SHOW_CART_READ_INFO 0

#define ENABLE_CART_READER  1

// --- Cartridge reader shield -----------------------------------------------
// Pin assignments taken from the reference CircuitPython implementation:
// https://github.com/cogliano/Fruit_Jam_ColecoVision_Cartridge_Reader
//
// The shield borrows pins the rest of the board also uses. GPIO 20/21 are the
// audio codec's I2C bus and GPIO 8/9 are the debug UART, so cart_present()
// hands them back when no cartridge is found. Configure the codec BEFORE
// touching the cartridge, which is the order main() already uses.
// LATCH PIN VARIANT. The reference project contradicts itself here, and the
// two sources cannot both be right:
//
//   0 = latch on GPIO 43 (board A3), data bit 6 on GPIO 8   [code.py]
//   1 = latch on GPIO 8,             data bit 6 on GPIO 43  [README table]
//
// code.py drives A3 as the latch and lists D8 among the data pins; the
// README's wiring table runs GPIO 8 to 74HC595 pin 12, which is RCLK. The
// comments in code.py mention "version 1" and "version 2" boards, so these are
// probably different shield revisions.
//
// Symptom of getting it wrong: the address never reaches the cartridge, so
// every offset returns the same byte.
//
// Both variants showed that symptom while the shift registers were being
// clocked on the wrong SPI bus, so neither was actually ruled out. Back to 0
// (code.py's reading) now that SPI1 is used; try 1 if the address is still
// dead.
#define CART_LATCH_VARIANT  0

// Address lines and CS 0xE000 are clocked out over SPI1 on GPIO 30 (SCK) and
// GPIO 31 (MOSI).
//
// NOT the SD card's SPI0. GPIO 34/35 serve the microSD socket directly and are
// not brought out on the 2x16 header, so a shield cannot reach them -- driving
// them talked to nothing, which is why chip selects worked while the address
// bus stayed dead. GPIO 28/30/31 are SPI1's MISO/SCK/MOSI and ARE on the
// header; they double as the ESP32-C6 link, which the shield takes over.
#define CART_SPI_PORT       spi1
#define PIN_CART_SCK        30
#define PIN_CART_MOSI       31
#define CART_SPI_BAUD       4000000

// Data bus D0..D7. Read only; never driven as outputs. Bit 6 swaps with the
// latch pin between variants -- see CART_LATCH_VARIANT above.
#if CART_LATCH_VARIANT
  #define PIN_CART_LATCH    8
  #define CART_DATA_PINS    { 7, 45, 41, 42, 44, 6, 43, 9 }
#else
  #define PIN_CART_LATCH    43
  #define CART_DATA_PINS    { 7, 45, 41, 42, 44, 6, 8, 9 }
#endif

// Chip selects for 0x8000 / 0xA000 / 0xC000, active low. 0xE000 lives on bit
// 15 of the shift register chain instead -- see cart_reader.cpp.
#define CART_CS_PINS        { 10, 20, 21 }

// How long to wait after asserting an address and chip select before sampling
// the data bus, in microseconds.
//
// It has to cover the 74HC595 propagation delay plus the ROM's access time.
// Period mask ROMs are typically 200-450 ns, but third-party and later
// cartridges can be considerably slower, and the shield adds its own delay.
//
// The failure is not obvious: bytes come back partly correct and decay towards
// zero rather than reading as garbage, so a cartridge looks unrecognised while
// the address bus and everything else test fine. If a particular cartridge is
// not detected but the probe shows the address bus working, raise this first.
#define CART_ACCESS_US      8

// Read every byte twice and require the two to agree, retrying a few times.
// Costs roughly double the dump time -- still under a second for 32 KB -- and
// turns a marginal read into a correct one rather than a silent corruption.
// Trim a mirrored tail from the last chip of a cartridge.
//
// Chip selects are 8 KB, so a read is always a multiple of 8 KB -- but a
// cartridge can finish with a smaller chip. A 4 KB chip in an 8 KB window has
// A12 unconnected, so it answers to both halves and the second 4 KB read back
// is the first one again. A 20 KB cartridge therefore reads as 24 KB with the
// tail duplicated.
//
// Set to 0 to keep whatever the hardware returns.
// How many times a bank that reads as one repeated value is re-tested before
// it is accepted as an empty socket. An absent chip is uniform every time; a
// bus that has not settled is not, so retrying separates the two.
#define CART_EMPTY_RETRIES  3

// How many times bank detection is attempted before a cartridge is accepted as
// not bank-switched.
//
// Detection works by selecting bank n and checking whether it reads back the
// same as bank 0, which it does once n passes the real bank count. On a real
// MegaCart some count always matches. When none does, the reads disagreed with
// themselves -- and a single disagreeing pass used to be enough to conclude
// "not banked", which reads a bank-switched cartridge as its first 32 KB and
// starts a game that cannot run. Each attempt is independent, so a cartridge
// is only called unbanked when every attempt says so.
#define CART_DETECT_RETRIES 3

// Override the detected bank count. 0 uses detection; otherwise this many
// 16 KB banks are read regardless of what detection concluded.
//
// Diagnostic only -- leave at 0 for normal use, where it would force this many
// banks onto every cartridge including a 16 KB one.
//
// It was added to test a 1024 KB Opcode cartridge that read as 32 KB, and it
// settled the question: forcing 64 banks produced 64 identical copies of the
// same 16 KB, because that cartridge's mapper never responded to the bank
// select at all. Forcing a count cannot help when selecting does nothing.
#define CART_FORCE_BANKS    0

// Show one byte from the start of the switchable window for each of the first
// 16 banks, after selecting that bank. All sixteen identical means selecting
// a bank changes nothing, which is detection's problem rather than the
// cartridge's. Requires SHOW_CART_READ_INFO.
#define SHOW_CART_BANK_PROBE 0

// Probe whether the cartridge drives the data bus at the Super Game Cart's
// bank registers, 0xFFFC-0xFFFF. READS ONLY -- nothing is driven, so this is
// safe on any cartridge, and it is the test that has to pass before
// CART_ALLOW_DATA_WRITE is worth switching on.
//
// "float" means the cartridge leaves those addresses alone, so the shield
// could drive the bank number there without fighting it. "driven" means the
// cartridge supplies data and driving would put roughly 22 mA a line through
// pads rated for about 12 mA, with no series resistors to limit it.
#define SHOW_CART_WRITE_PROBE 0

// Show which bank register moves which window. Answered the question it was
// built for -- on a Time Pilot cartridge only 0xFFFF is a register, and it
// moves 0xC000 and 0xE000 together -- so it is off. Turn it on for an
// unfamiliar cartridge whose banking does not come out.
#define SHOW_CART_MAP_PROBE 0

// Show which data lines reach the bank register, and how many distinct banks
// the low bits can select. For a cartridge whose bank count comes out far too
// small -- the signature of some data lines not arriving.
#define SHOW_CART_BIT_WALK  0

// Print the raw fingerprint of the switchable window for bank values 0-7,
// swept twice. Numbers rather than a verdict, for when the derived answers
// disagree with each other.
#define SHOW_CART_FINGERPRINTS 0

// Try the plain bank value at all four register addresses, and the strobe form
// at 0xFFFF. The combinations never tested at a reliable hold time.
#define SHOW_CART_ENCODING 0

// Which individual data lines reach the bank register, four trials each. The
// confirming measurement for a cartridge where only some of the value arrives.
#define SHOW_CART_LINE_WALK 0

// The control: how repeatable a reading of the switchable window is, with and
// without writing to the cartridge. Everything else here depends on it.
#define SHOW_CART_STABILITY 0

// Sweep the write hold time and report how repeatable an identical write is at
// each. For a cartridge where the same write gives different results.
#define SHOW_CART_WRITE_TIMING 0

// Let the shield DRIVE the data bus to set a Super Game Cart bank register.
//
// Off, and it should stay off until SHOW_CART_WRITE_PROBE has reported that
// those addresses float. D0-D7 go straight from the cartridge to the RP2350
// with no buffer and no series resistors, so a cartridge driving 5V against a
// pad driving low is limited only by the two output impedances -- about 22 mA
// a line at the weakest drive setting, against roughly 12 mA recommended.
// Brief pulses, but out of spec.
//
// Even when it works there is a second unknown: the RP2350 drives 3.3V and the
// cartridge logic runs at 5V, so a high may not clear the CPLD's input
// threshold. A TTL-level input (about 2.0 V) is fine; a true 5V CMOS one
// (about 3.5 V) is not. Nothing is damaged by trying -- it simply will not
// switch.
//
// 330 ohms in series on each data line would make contention survivable and
// still leave valid levels, and is the cheap way to make this safe.
#define CART_ALLOW_DATA_WRITE 0

// How long the "cartridge not supported" screen stays up, in milliseconds.
//
// 0 waits for a button instead, which is the default: the message explains why
// a cartridge will not run, and four seconds was not long enough to read it.
// Waiting costs nothing here, because the cartridge cannot be played either
// way -- there is no game behind the screen to get to.
#define CART_UNSUPPORTED_MS 0

// Drive strength and timing for those writes.
//
// 12 mA, the stiffest the pad offers. The weakest setting was insurance
// against contention, and the FFF0-FFFF dump proved there is none at the
// register addresses -- the cartridge lets go of the bus there. What is left
// to fight is the shield's own pull-downs on D0-D7 and the gap between 3.3 V
// logic and 5 V inputs, and for those the stiffest driver is simply better.
#define CART_WRITE_DRIVE    GPIO_DRIVE_STRENGTH_12MA

// Microseconds per phase of a register write. A CPLD needs nanoseconds; this
// is slow on purpose, since the whole write happens a few hundred times.
#define CART_WRITE_US       512

// Microseconds to let the data bus settle after a write, before reading.
//
// The pads are released to inputs with pull-downs, and under RP2350-E9 that
// takes real time to reach a trustworthy level. Too short and the first reads
// after a write carry the written value back, which is indistinguishable from
// the cartridge having switched a bank.
#define CART_SETTLE_US      1000

// How a bank number is encoded onto the data bus for a write-selected
// cartridge: value = (bank << CART_BANK_SHIFT) | CART_BANK_STROBE.
//
// Measured, not assumed. Sweeping values 0-7 on a Time Pilot cartridge gave
// one fingerprint for every EVEN value and four different ones for the odd
// values -- D0 gating whether anything happens at all, with the bank number
// carried on the bits above it. A shift of 0 with no strobe is the plain
// encoding, for any cartridge that wants the bank number as-is.
#define CART_BANK_SHIFT     0
#define CART_BANK_STROBE    0

#define CART_TRIM_MIRROR    1

// Trim an erased tail from the last chip of a cartridge.
//
// The other way a 20 KB cartridge is built: an 8 KB chip in the last socket
// with only its lower half programmed, the rest left erased. That tail is not
// a mirror of anything -- it is solid 0xFF, or 0x00 on a mask ROM -- so the
// mirror trim above does not touch it and the read comes back 24 KB.
//
// Halved down to a 1 KB floor, the last bank only, and only while the whole
// upper half is the same erased byte. Set to 0 to keep the full chip.
#define CART_TRIM_BLANK     1

#define CART_VERIFY_READS   1

// Set to 0 to skip video_init() entirely. Everything still runs -- USB, SD,
// the emulator -- there is just no DVI output and the menu draws into a
// framebuffer nobody scans out. Use this to prove whether a USB or SD problem
// is caused by the HSTX driver: if it goes away with video off, the video
// driver's DMA or interrupt load is the culprit, not USB or SD.
#define ENABLE_VIDEO        1

// Set to 0 to compile out the USB host stack (gamepads). The MSC drag-and-drop
// device on the USB-C port is unaffected, and the menu is still navigable with
// board Buttons 2 and 3. Use this to confirm whether a hang is coming from
// Pico-PIO-USB: the host stack is by far the most timing-sensitive thing in
// this project, and it is sensitive to clk_sys in particular.
#define ENABLE_USB_HOST     1

// Which core runs the USB host stack.
//   1 = core 1 (default; keeps PIO-USB away from the video interrupt)
//   0 = core 0 (matches the simplest reference examples)
// tuh_init() and tuh_task() must run on the SAME core, which this guarantees.
// Provided for bisecting a tuh_init() hang, not as a tuning knob.
#define USB_HOST_ON_CORE1   1

// ...except that pico_hdmi owns core 1 outright -- video_output_core1_run()
// never returns -- so the host has to live on core 0 there, whatever the
// setting above says.
//
// Forcing it here rather than special-casing each call site is what matters:
// every `#if !USB_HOST_ON_CORE1` guard in menu.cpp, fatal() and the emulator
// loop then services the stack automatically. Leaving it at 1 while the host
// actually ran on core 0 meant the menu never called tuh_task(), so nothing
// could enumerate: "USB: 0 devices, 0 HID, 0 pads".
#if VIDEO_DRIVER == VIDEO_DRIVER_PICO_HDMI
  #undef  USB_HOST_ON_CORE1
  #define USB_HOST_ON_CORE1 0
#endif

// Set to 0 to compile out audio entirely. In the confirmed-working USB tester,
// core 1 runs NOTHING but tuh_task() -- no audio, no PIO2, no second DMA pair.
// Turning this off makes our core 1 match that exactly, which is worth testing
// before concluding tuh_init() is unfixable here.
#define ENABLE_AUDIO        1

// Set to 1 to show the raw HID report from controller 0 as hex in the menu
// footer, refreshed live, along with the report length and a running count of
// reports received.
//
// This is how the button mapping in usb_host.cpp was worked out, and it is the
// tool to reach for if a different controller decodes wrongly: hold each
// direction and button in turn and read off which byte and bit changes. The
// menu grows a fourth footer row when this is on.
// Require Button 1 to be pressed during a short window at boot before the SD
// card is offered to a host computer as a USB drive.
//
//   1 = drive only appears if Button 1 is pressed during the window below
//   0 = drive always appears (previous behaviour)
//
// Worth having on: while a host has the volume mounted the emulator must not
// touch the filesystem, so the menu blocks. With the gate on, plugging into a
// PC purely for power no longer locks you out of the browser.
#define MSC_REQUIRES_BUTTON 1

// How long to watch for that press, in milliseconds. The window costs this
// much on every boot when nothing is pressed, so keep it short. Ignored when
// MSC_REQUIRES_BUTTON is 0.
#define MSC_BUTTON_WINDOW_MS 2000

// Set to 1 to replace the emulator's sound with a steady 440 Hz tone. This
// separates two very different faults: no tone means the I2S path, the codec
// or the amplifier is broken; a tone but no game sound means the problem is in
// the PSG or in how the emulator drives it.
// Which PIO block runs the I2S output: 0, 1 or 2.
//
// PIO2 by default, because Pico-PIO-USB occupies PIO0 (its TX program) and
// PIO1 (RX and end-of-packet). PIO1 still has two free state machines though,
// so switching to 1 is worth trying if PIO2 misbehaves -- it is the one block
// in this design that nothing else has exercised.
#define AUDIO_PIO_INSTANCE  2

// Feed I2S from the CPU instead of by DMA.
//
// Diagnostic. core 1 pushes each sample with pio_sm_put_blocking() rather than
// handing buffers to a DMA chain. If sound appears in this mode the state
// machine and the codec are both fine and the fault is in the DMA setup; if it
// is still silent -- or the push blocks forever, freezing the pad in the menu
// -- the state machine is not pulling from its FIFO and the DMA was never the
// problem.
// ---------------------------------------------------------------------------
// Where emulator sound goes.
//
//   AUDIO_SINK_CODEC  TLV320DAC3100 -> headphone jack / speaker connector
//   AUDIO_SINK_HDMI   embedded in the HDMI stream as data islands
//
// HDMI audio is NOT implemented yet -- see the note in README.md. Selecting it
// raises a #error rather than building something silently mute, because the
// codec path works today and quietly losing it would be worse than not
// building. Flip the default to AUDIO_SINK_HDMI once the transport lands.
// ---------------------------------------------------------------------------
#define AUDIO_SINK_CODEC    0
#define AUDIO_SINK_HDMI     1

#define AUDIO_SINK          AUDIO_SINK_HDMI

// How many data island packets to keep queued. Each carries four samples, so
// 200 packets is 800 samples -- about 18 ms at 44.1 kHz. Enough to ride out a
// slow frame without adding noticeable latency.
#define HDMI_AUDIO_QUEUE_TARGET 200

// DMA channel PIO-USB transmits on. PIO_USB_DEFAULT_CONFIG hardcodes 0 without
// claiming it, so we reserve it and hand it over just before tuh_init().
//
// pico_hdmi hardcodes channels 0 AND 1 for its own ping-pong and claims them
// by name inside video_output_init(). dma_channel_claim() panics on a channel
// that is already taken, and a panic reads as a hard fault -- so with that
// driver PIO-USB has to sit elsewhere.
#if VIDEO_DRIVER == VIDEO_DRIVER_PICO_HDMI
  #define PIO_USB_TX_DMA_CH   2
#else
  #define PIO_USB_TX_DMA_CH   0
#endif

#if AUDIO_SINK == AUDIO_SINK_HDMI && VIDEO_DRIVER != VIDEO_DRIVER_PICO_HDMI
#error "AUDIO_SINK_HDMI needs VIDEO_DRIVER_PICO_HDMI: the built-in HSTX driver emits no data islands."
#endif

// Which output the codec drives.
//   1 = mono speaker connector (class-D amp; needs the board on 5V)
//   0 = headphone jack only
// Both can be on at once, but the class-D amp adds noise to the headphone
// output, so Adafruit recommend against it.
// Page 1, register 0x23: output mixer routing.
//
// Sources disagree on the bit assignment for this part: some place DAC_L->HPL
// and DAC_R->HPR at D6/D2 (0x44), others at D7/D3 (0x88) with D6/D2 being the
// analog inputs instead. 0x44 alone produced running DACs, powered headphone
// drivers and complete silence -- consistent with having routed the analog
// inputs rather than the DAC.
//
// A confirmed-working sequence for this part uses 0x44, so that is the
// default. 0x88 is worth trying only if 0x44 produces nothing.
#define TLV_HP_ROUTING      0x44

// Page 1 registers 0x24 / 0x25: analog volume to HPL / HPR.
//   D7    1 = HPL/HPR connected to the analog volume block, 0 = disconnected
//   D6:D0 attenuation, 0x00 = 0 dB, larger = quieter
//
// 0x80 = connected at 0 dB. A widely circulated script uses 0x70 and comments
// it "routed, 0 dB", but 0x70 has D7 clear and therefore disconnects the path
// entirely -- following that comment cost two builds here.
//
// If it is too loud, keep D7 set and raise the low bits: 0x88 is about -4 dB,
// 0x90 about -8 dB.
#define TLV_HP_VOLUME       0x80

#define AUDIO_USE_SPEAKER   0

#define AUDIO_CPU_FEED      0

#define AUDIO_TEST_TONE     0

// Show a cartridge probe on the menu's status line in place of the controller
// count. Eight bytes:
//
//   first four   bank 0 at 0x0000, 0x0001, 0x1555, 0x1AAA
//   next three   banks 1, 2, 3 at offset 0
//   last         bank 0 at 0x0000 again
//
// Reading it:
//   first four all identical  the address is not reaching the cartridge --
//                             the shift registers are not latching, so try
//                             the other CART_LATCH_VARIANT
//   first four vary           address bus works; if there is still no AA 55
//                             or 55 AA the data bit order is wrong
//   everything 00             nothing driving the bus at all
//   a constant value, no cart  normal. With the slot empty the data bus
//                             floats, and RP2350 A2 erratum E9 lets a
//                             floating input latch high despite the internal
//                             pull-down -- 0xC0 is what an empty slot reads
//                             on at least one board. Harmless: it is not a
//                             valid header, so nothing is falsely detected.
//   last byte != first        readings unstable, suspect timing
// ---------------------------------------------------------------------------
// Boot diagnostics: the long-pulse build check, the numbered boot-progress
// blinks, and the per-call stage blinks inside video_init() and
// usb_host_init().
//
// These were how every bring-up problem in this project got located, and they
// are worth turning back on the moment something stops working. But they cost
// about 25 seconds of boot -- roughly 90% of it -- because each blink group
// deliberately pauses long enough to be counted.
//
// FATAL error codes are NOT affected. A failure still blinks its code forever,
// which is the one signal that must always be available.
// ---------------------------------------------------------------------------
#define BOOT_DIAGNOSTICS    0

// Stage blinks inside usb_host_init(). Requires BOOT_DIAGNOSTICS.
#define USB_HOST_STAGE_BLINK 0

// Show the emulated Z80's state in the border below the picture during play.
// Costs nothing visually -- the 256x192 image leaves rows 27-29 empty -- and
// answers what a "crash" actually is: a runaway PC, a HALT with interrupts
// disabled, or a stack that has wandered out of the 1 KB of RAM.
#define EMU_DEBUG_OVERLAY   0

// ---------------------------------------------------------------------------
// Boot title sequence: the logo fades up in the centre of the screen, a light
// sweeps across it, it holds, then fades out and the cartridge menu fades in.
//
// Skipped when a cartridge is fitted (that boots straight into the game) and
// when the SD card is mounted as a USB drive (that screen owns the display).
// Any controller or board button press abandons it and goes straight to the
// menu.
// ---------------------------------------------------------------------------
#define TITLE_SEQUENCE        1     // 0 disables it entirely

// Held black before the animation starts, to let the HDMI display lock onto
// the signal. Sinks commonly need 2-5 seconds from when the source starts
// driving, and the fade and sweep are over 1.7 s in -- without this delay they
// can happen entirely while the screen is still blank.
// Play the start-up chime with the title sequence. Set to 0 to drop the
// sample data entirely and reclaim about 17 KB of SRAM.
//
// RAM is the binding constraint in this project: the image is built
// copy_to_ram, and with the 150 KB framebuffer, the 32 KB cartridge buffer and
// the VDP's 16 KB of VRAM, the main 512 KB region is close to full. If a
// future change runs out of room, this is the cheapest thing to give up.
#define TITLE_SOUND           1

#define TITLE_SYNC_DELAY_MS  2000

#define TITLE_FADE_IN_MS      700   // logo fades up from black
#define TITLE_SWEEP_DELAY_MS  500   // pause after the fade before the sweep
#define TITLE_SOUND_DELAY_MS  500   // pause after the fade before the chime
#define TITLE_SWEEP_MS       1000   // light travels left to right across it
#define TITLE_HOLD_MS        3000   // logo sits there
#define TITLE_FADE_OUT_MS     700   // logo fades back to black
#define TITLE_MENU_FADE_MS    500   // cartridge menu fades in

// ---------------------------------------------------------------------------
// Menu screen saver: the logo bounces around the screen after a period with no
// controller or button input. Any input restores the menu, and the press that
// wakes it is swallowed rather than acting on the list.
// ---------------------------------------------------------------------------

// Idle time before it starts, in seconds. 0 disables it entirely.
#define MENU_SAVER_TIMEOUT_S  120

// When the saver starts, the menu fades to black around the logo over this
// many milliseconds, and then everything holds still for the pause below
// before the logo begins to move. Either may be 0 to skip that stage.
#define MENU_SAVER_FADE_MS    1500
#define MENU_SAVER_PAUSE_MS   500

// Seconds for the logo to travel from the top of the screen to the bottom.
// Smaller is faster. The horizontal speed is the same in pixels per second, so
// the logo moves at 45 degrees and the two axes drift in and out of phase
// instead of retracing one path.
#define MENU_SAVER_BOUNCE_S   5

#define SHOW_CART_DEBUG     0

#define SHOW_HID_DEBUG      0

// Raw input readout on the boot options menu.
//
// Three failures look identical from the outside -- the selection will not
// move while a pad is named at the bottom of the screen -- and they need
// opposite fixes:
//
//   reports frozen      the count stops rising while a button is held, so
//                       the pad is enumerated but its IN transfers are not
//                       completing. A USB or power problem, not a menu one.
//   decoded to nothing  the count rises and the raw bytes change, but the
//                       mask stays 0000: the report is arriving and the
//                       decoder is not recognising the keypad in it.
//   stuck held          the mask never returns to 0000, so the menu is
//                       swallowing input while it waits for a release.
//
// R is the running report total, M0/M1 the decoded MENU_* masks, B the board
// buttons, S the swallow flag, and the second line the first eight bytes of
// pad 0's last report with its length.
#define SHOW_BOOT_INPUT_DEBUG 0

// Passes a board button must read released before a press from it counts.
//
// At 5 ms a pass, 40 is about a fifth of a second. It does two jobs: the press
// that opened a screen is swallowed until released, and a pin that floats low
// -- as GPIO 4 and 5 do with an expansion module fitted -- never reports
// anything, because it never accumulates that much continuous release.
// Arming latches per screen, so rapid tapping afterwards is not throttled.
// Raise it if a floating pin still gets through; lower it if the first board
// press after a screen opens feels ignored. The controller is unaffected.
#define BOARD_ARM_RELEASE_PASSES 40

// Print one line on the serial console (115200 baud, on the pins set by
// PICO_DEFAULT_UART_* in CMakeLists.txt) whenever a controller's keypad key
// or action buttons change
// during play -- after all mapping, so it is exactly what the emulated
// ColecoVision sees. For checking pad and keyboard mappings without a game
// that displays them. Each line can block for ~3 ms while the UART drains.
#define SERIAL_INPUT_LOG    0

// Build identifier, shown on the cartridge menu's title bar.
//
// Exists so "is the board actually running the code I just changed?" is
// answerable at a glance. A stale binary once produced button readings that
// perfectly matched an older decoder, and it took a full round of analysis to
// realise the source and the firmware had diverged. Bump this whenever you
// change something you intend to test.
// Release version, shown in the menu title band beside the build ID.
//
// The two are combined as "v<version> <build>". The band is only 15 characters
// wide to the right of the logo, so a longer form such as
// "version 2.0 (build 115)" would run into the artwork.
#define ACJ_VERSION         "2.1"

#define ACJ_BUILD_ID        "bld 151"

// ---------------------------------------------------------------------------
// USB clock test mode overrides. Placed last so they win over the settings
// above regardless of where those appear in this file.
// ---------------------------------------------------------------------------
#if USB_CLOCK_TEST_MODE
  #undef  ENABLE_VIDEO
  #define ENABLE_VIDEO      0         // no 126 MHz source in this mode
#endif
