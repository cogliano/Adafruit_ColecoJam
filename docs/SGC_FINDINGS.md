# Opcode Super Game Cartridge — what was measured

A record of an investigation into why Opcode's Super Game Cartridge titles
(Time Pilot being the one tested) cannot be read through the Fruit Jam
cartridge shield. Written down because the conclusion is a hardware one, and
because several plausible-looking intermediate conclusions were wrong.

## The cartridge

Time Pilot (Arcade), Opcode Games, 1024 KB, on an SGC board with a CPLD
handling bank switching. Not a MegaCart: the MegaCart scheme selects a bank by
*reading* `0xFFC0+n`, and that does nothing at all to this cartridge.

## What is established

Measured with reads only, and therefore trustworthy:

* **Reads are perfect.** Eight fingerprint sweeps of the `0xC000` window, 256
  samples each, gave one identical result every time.
* **The cartridge releases the data bus at `0xFFFC-0xFFFF`.** A dump of
  `0xFFF0-0xFFFF` read `07 3D 28 02 18 64 21 99 29 35 7E FE` — varied data,
  every byte a valid Z80 opcode — and then `C0 C0 C0 C0`, the floating level.
  The data stops exactly where the bank registers begin, which is a mapper
  disabling its flash output over its own registers.
* **A flat 32 KB read gives bank 63 at `0x8000` and an arbitrary bank at
  `0xC000`.** The game starts, calls into `0xC000`, gets the wrong bank, and
  jumps into its own header vector table at `0x801E` where `C3 38 00` decodes
  as `JP 0038`. Blank screen, VDP never programmed, SGM ports never touched.

Measured by driving the data bus, at a 512 µs hold time where an identical
write repeats perfectly (16 trials, four separate timings):

* **`0xFFFF` is a real register.** Writing the plain bank value there changes
  what the `0xC000` window shows. `0xFFFC`, `0xFFFD` and `0xFFFE` do nothing.
* **Exactly one data line reaches it.** Four trials per line: `D0` changes the
  window every time, `D1`-`D7` never do. Two independent results agree --
  plain values 0-7 give 2 distinct window states (D0 alternating), and
  `(n<<1)|1` values give 1 (D0 always high).

So the protocol, the address and the encoding are all correct, and seven of
eight data lines cannot drive the CPLD's input. One line selects bank 0 or
bank 1: 32 KB of a megabyte.

## Why

`D0-D7` run straight from the cartridge connector to the RP2350 with no buffer,
no level shifter and no series resistance. The pads drive 3.3 V into 5 V
cartridge logic. A TTL-level input (V_IH about 2.0 V) would be satisfied; a
5 V CMOS input (about 3.5 V) is never reached.

The timing evidence supports this over a digital explanation. A CPLD settles in
nanoseconds, but writes here were random at 2-32 µs and became reliable only
past 512 µs -- the signature of a node creeping toward a threshold it barely
crosses, not of setup time. That `D0` works and the others do not is then a
matter of per-line loading; the lines already differ, as an undriven bus reading
`0xC0` shows (`D6` and `D7` high, the rest low).

## What would fix it

A bus transceiver with proper 5 V translation on `D0-D7`, direction-controlled.
Series resistors alone will not do it: with the flash sourcing 5 V through
about 50 Ω and the pad pulling low through 330 Ω the node sits near 4.3 V, so
resistors protect the pads but corrupt the write.

## What works today

* MegaCart **cartridges** dump and play through the shield -- read-based
  selection needs no data drive. Verified layout: `0x8000-0xBFFF` fixed,
  `0xC000-0xFFFF` switchable 16 KB at a time.
* MegaCart **ROM files** up to 1 MB play from SD. Dragon's Lair, 256 KB,
  16 banks, confirmed on hardware.
* The emulator carries the OCM mapper for **ROM files** of Opcode titles,
  detected by CRC32 (see `src/emu/game_db.h`). Five of the eleven listed titles
  need an F18A, which is not emulated, and the loader says so.

## Conclusions that were wrong along the way

Kept deliberately, because each looked convincing at the time.

1. *"The cartridge drives the register bus, do not drive."* The history test
   used can only prove a bus floating, never prove it driven; `C0`/`40` was the
   E9 floating signature, not data.
2. *"Writes work, and `0xFFFF` moves `0xC000` and `0xE000` together."* The
   probe's own window hash swept through `0xFFC0-0xFFFF` and switched banks
   while measuring.
3. *"`D0` is a strobe and the bank rides on the upper bits."* The even/odd
   split was instability that scaled with how many lines were driven high.

All three came from reading structure into measurements that did not repeat.
The control that settled it -- fingerprint the window eight times with nothing
written at all -- should have been the first measurement, not the tenth.
