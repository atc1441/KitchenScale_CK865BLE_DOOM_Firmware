# DOOM on a CK865BLE kitchen scale

Custom firmware for a cheap kitchen scale built around the Onmicro **HS6621CG**
(Cortex-M4F, 64 MHz).

**It stays a kitchen scale.** Weighing, tare, a weight history, a settings
menu, a battery gauge - everything the original did, and more of it. DOOM is
one entry in that menu, and one setting hides it again. You can keep the
scale in the kitchen and never open the game.

Flashing does overwrite things. Three of them: one 4 KB sector of the stock
firmware, so it can hand over to us; a stretch of internal flash the stock
never used; and the upper half of the external flash, where the game data
goes. The stock firmware itself still boots, and the installer keeps a copy
of the one sector it changes, so `--restore` puts the scale back to the
firmware it was sold with. The full list is
[further down](#what-exactly-gets-written).

This repo is made together with this explanation video:(click on it)

[![YoutubeVideo](https://img.youtube.com/vi/KdlHvkbaw4I/0.jpg)](https://www.youtube.com/watch?v=KdlHvkbaw4I)

<img src="docs/scale-doom.jpg" width="460" alt="DOOM running on the scale">

*E1M1, on a kitchen scale.*

---

## What it does

### As a scale

* Weighing with tare, in grams, with a stability detector
* A history of the last 12 weights, kept across power cycles
* Battery voltage **and** percentage, from a measured discharge curve
* Charge detection: `CHARGING` / `FULL`, read from the charger's own status
  lines. While a cable is plugged in the scale never switches itself off, and
  the manual `STANDBY` entry is greyed out
* Deep sleep at **30 µA**, woken by a press on the knob. A countdown in the
  battery row says how long is left
* A picture screen and a status screen (uptime, image size, stack, free RAM)

<img src="docs/scale-menu.jpg" width="420" alt="weighing, with a wallpaper behind the menu">

### Settings

Language (English / German), brightness in five measured steps, auto-dim after
a while, standby time, six colour schemes, three wallpapers for the main
screen, volume in four steps, boot and shutdown melodies, DOOM on/off, DOOM
sound on/off, clear history.

Every setting shows the step below and the step above in grey, so you can see
where you are in the ladder before you turn.

<img src="docs/settings.png" width="380" alt="the settings screen">

*The screen pictures from here on come off the panel itself: the firmware
mirrors every pixel it sends over the debug port, so these are what the glass
got.*

`DOOM: off` hides DOOM and all its settings completely - a child-friendly scale
with one switch:

<img src="docs/no-doom.png" width="380" alt="the menu with DOOM switched off">

While a charger is plugged in the scale stays awake, and the manual `STANDBY`
entry says why it will not do anything:

<img src="docs/charging.png" width="380" alt="STANDBY greyed out while charging">

### As a DOOM machine

* The full shareware episode (E1), streamed from the external 8 MB flash
* About **6 frames a second** at 320×240, with a two-pass strip renderer that
  never holds a framebuffer - there is no RAM for one
* **The knob turns you**: one detent is exactly 15°, whatever the frame rate.
  24 clicks is a full circle
* Knob with the button held: walk forward and back
* A tap on the button: fire, and open doors
* Hold it about a second: the DOOM menu. Hold it four: quit
* Ten taps in a row without turning: back to the scale. Turning the knob breaks
  that chain, so firing in a fight never drops you out
* **The pan is a trigger.** Press the weighing plate and the gun goes off

---

## Flashing it

### What you need

* A **J-Link** (or a clone that pylink talks to) on the scale's test pads
* Python 3 with `pylink-square`: `pip install -r requirements.txt`
* The firmware: either a [release](../../releases) or build it yourself
  (see below)

### Wiring

The board has labelled test pads:

| Pad | Meaning | J-Link |
|---|---|---|
| `TCK` | SWCLK | pin 9 |
| `TMS` | SWDIO | pin 7 |
| `GND` | ground | pin 4 |
| `VDD` | 3.3 V reference | pin 1 (VTref) |

`RX`, `TX` and `RESET` are also broken out but are not needed. There is an
unpopulated `RESET` pad next to C28/R27 if your scale will not answer on SWD
at all - connect it to J-Link pin 15 and use connect-under-reset.

The scale must be powered (battery in) while you flash.

### Install

```sh
pip install -r requirements.txt
python src/tools/install.py --data data/nor.bin
```

That writes four things to the internal flash and the game data to the external
one. Expect a few minutes for the data - it is 4 MiB at about 36 KB/s. Then
unplug the probe and press the knob.

If you only want the scale and no DOOM, leave `--data` off. The menu, the
settings and the weighing all work without the game data; only DOOM will not
start.

Have more than one probe plugged in? Pick yours with `JLINK_SN=<serial>`.

### Putting the stock firmware back

The first install saves your scale's own untouched hook sector in `backup/`.
**Keep that file.** With it:

```sh
python src/tools/install.py --restore
```

The scale is a stock scale again. Our image is still sitting in the unused
part of the flash, but nothing reaches it any more.

### What exactly gets written

| Where | What |
|---|---|
| `0x000000` | 80 bytes: the boot status byte that switches off the mask ROM's 500 ms crystal wait |
| `0x02B000` | the stock sector that holds the panel-init routine, with an 8-byte trampoline to our image. Nothing else in that sector is changed |
| `0x05B000` | the firmware image itself (~375 KB), in flash the stock never uses |
| `ext 0x400000` | the DOOM game data, on the **upper** half of the external flash. The lower half holds the stock firmware's resources and is left alone |

Nothing else of either flash is touched. The stock firmware's own code and
its resources stay where they are, which is why `--restore` is a single 4 KB
write and the scale runs its original firmware again.

The upper half of the external flash is the exception. On the scales seen so
far the stock firmware leaves it empty, but it is overwritten without asking.
To be sure, read it out first:

```sh
python src/tools/flasher.py read ext 0x400000 0x400000 upper-half-backup.bin
```

> **This installer is built for the `CK865_E1 v002.03` stock image.** It checks
> the bytes at the hook address before it writes anything and refuses if they
> look different, because a trampoline in the wrong place bricks the scale
> until you flash it back over SWD. If yours is refused, open an issue with
> what it printed.

---

## Building it

You need `arm-none-eabi-gcc` and `make`.

```sh
make -C src/doom doom
```

Out comes `src/doom/build/doom.bin` and `doom.elf`. The installer needs the ELF
too - it reads the reset vector out of it.

Every push to `main` builds the same thing in CI and publishes it as a release
with the binary, the game data and the flashing tools in one zip.

Two files are generated rather than written by hand, and the tools that made
them are in `src/tools/`: `mkpics.py` builds the wallpapers into
`src/fw/pics.c`, `mkfont.py` rasterises Noto Sans Bold into
`src/fw/font_aa.c`. Their **inputs are not in this repository** - the
photographs come from picsum.photos, and the font is read from
`C:/Windows/Fonts/NotoSansJP-Bold.ttf` or from whatever `FONT_DIR` points at.
You only need them if you want different pictures or a different typeface.

The four sizes in `mkfont.py` are not free choices: they are the largest at
which no string in the interface gets wider and no cell taller than before,
so no layout that fits today can stop fitting.

### Rebuilding the game data

`data/nor.bin` is a 4 MiB image with two FAT12 volumes; the upper one holds
`DOOM.DAT`. It is built from the shareware `doom1.wad` with the converter from
the [Vape DOOM port](https://github.com/atc1441/Vape_DOOM_ScreenShare) - see
that repo for the conversion steps. You only need this if you want a different
episode or your own maps.

---

## How it works

The stock firmware boots all the way through its own `main`: panel up and lit,
every clock running, both flashes mapped. Only then does it call its panel-init
routine at `0x0042BB84`. The trampoline sits there, so this firmware starts
from a fully initialised machine instead of from reset - which is why it needs
no clock setup, no pad configuration and no flash bring-up of its own.

Everything after that is ours: the panel driver, the load-cell reading, the
menu, the settings page in flash, the sleep path, and the platform layer the
DOOM engine sits on.

The renderer is not ours, see Credit below. It draws in horizontal strips and
streams map data from the serial flash through a record cache, because the
chip has 32 KB of usable RAM and a DOOM level does not fit in it.

---

## Credit

**The engine is [DMC100-Doom](https://github.com/ArturBieniek4/DMC100-Doom) by
Artur Bieniek.** That port is the reason any of this is possible: a DOOM built
to run on a meter with 32 KB of RAM, with a two-pass strip renderer that never
holds a framebuffer, map data streamed from serial flash, and a record cache in
place of the usual level-sized allocations. Stock DOOM needs several megabytes.

The port that brought it to this kind of hardware, and much of the platform
layer here, comes from the
[Vape DOOM port](https://github.com/atc1441/Vape_DOOM_ScreenShare).

DOOM itself is id Software's, released under the GPL in 1997.

---

## Licence

**GPL-2.0-or-later**, because the DOOM engine is. See [LICENSE](LICENSE) and
[LICENSES/](LICENSES).

Individual files carry SPDX headers. The engine and port are
GPL-2.0-or-later; a few helpers are MIT or BSD-3-Clause, see `LICENSES/`.

The screen font in `src/fw/font_aa.c` is rasterised from
[Noto Sans](https://fonts.google.com/noto), SIL Open Font License 1.1. Only
the bitmaps are here, not the font software.

The three wallpapers in `src/fw/pics.c` are photographs from
[Lorem Picsum](https://picsum.photos), served under the Unsplash licence.

`data/nor.bin` is built from the DOOM **shareware** WAD, which id Software
released for free distribution. It contains no commercial DOOM content.

---

## Hardware, for the record

| | |
|---|---|
| SoC | Onmicro HS6621CG, Cortex-M4F at 64 MHz, 1 MB internal flash |
| RAM | 32 KB usable by this firmware |
| Display | 320×240 ST7789, driven through the SoC's SFB controller |
| Storage | 8 MB SPI NOR: lower half stock resources, upper half DOOM |
| Input | one rotary encoder with a push button - and the weighing plate |
| Sound | a piezo, driven as a PWM square wave |
| Power | single lithium cell, TP4056-style charger with CHRG/STDBY status lines |

The scale in the photographs is sold as a *Pedete* kitchen scale. The name on
the case is not what matters - the board inside is marked **CK865BLE**, and
the installer checks the stock firmware before it writes anything, so a scale
that is not this one is refused rather than broken.

Onmicro publish no datasheet and no SDK. Everything here was worked out from
the stock firmware itself.
