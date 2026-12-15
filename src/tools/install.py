#!/usr/bin/env python3
"""Install the custom firmware on a CK865BLE kitchen scale, over SWD.

The stock firmware is not replaced.  It boots all the way through its own
main -- panel up and lit, clocks running, both flashes mapped -- and only
then calls its panel-init routine at 0x0042BB84.  An eight byte trampoline
there hands control to our image, which therefore starts from a fully
initialised machine.

That one 4 KB sector is the only piece of stock code this touches, and the
backup taken on the first install puts it back -- so --restore is a single
write and the scale runs its original firmware again.  The image itself goes
into flash the stock never used, and the game data onto the upper half of the
external flash, which the stock leaves empty on every scale seen so far.

Four writes, in this order:

  1. the stock hook sector, so the scale boots stock and stays quiet while
     the big write runs (a half-written image resets the chip over and over
     and the flasher's RAM stub does not survive that -- every failed write
     during development was this)
  2. the firmware image into the erased space at offset 0x5B000
  3. the hook sector again, this time with the trampoline patched in
  4. eighty bytes into the empty sector 0, which switch off the mask ROM's
     500 ms crystal wait (see EARLY_STUB below)

    python src/tools/install.py                 install the firmware
    python src/tools/install.py --data nor.bin  ... and the DOOM game data
    python src/tools/install.py --restore       put the stock firmware back

Needs a J-Link (or clone) wired to SWDIO, SWCLK, GND and VCC, `pylink-square`
installed, and the firmware built with `make -C src/doom doom`.  If more than
one probe is attached, pick one with JLINK_SN=<serial>.
"""
import argparse
import os
import struct
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import flasher  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
FW = os.path.join(ROOT, "src", "doom", "build", "doom.bin")
ELF = os.path.join(ROOT, "src", "doom", "build", "doom.elf")
BACKUP = os.path.join(ROOT, "backup")

# Entry of the stock panel-init routine: the stock clock and pad bring-up
# has run, the panel has not been touched yet.
HOOK_ADDR = 0x0042BB84
SECTOR = 0x2B000               # the 4 KB sector that holds it
FW_OFF = 0x5B000               # where our image goes
SETTINGS_OFF = 0xDB000         # our settings page -- the image must stay below

# What the stock firmware looks like at those two places.  Checked before
# anything is written: a scale with different stock software would get a
# trampoline pointing into the middle of some other routine.
SIG_HOOK = bytes((0x30, 0xB5, 0x93, 0xB0, 0x48, 0x22))
DELAY_ADDR = 0x0042B75E
SIG_DELAY = bytes((0x78, 0x20, 0xDA, 0xF4))

# The trampoline: ldr.w pc, [pc, #0] followed by the absolute target.
TRAMPOLINE = bytes((0xDF, 0xF8, 0x00, 0xF0))

# Sector 0: the boot status byte and a small clock stub.
#
# The mask ROM waits 500 ms for the crystal at 0x00100262 unless the status
# byte at internal flash offset 0 has 0xA0 in its high nibble (the test is
# at 0x00100250).  Coming out of deep sleep the core runs that wait at about
# 1 MHz, so the 500 ms become fifteen seconds and the display appears long
# after the button was pressed.  With the byte set it is skipped and the
# picture is there 0.6 s after the press.
#
# Sector 0 is otherwise empty on this device -- the first used byte is at
# offset 0x117B -- so this costs nothing.  The other three bytes stay 0xFF,
# which keeps every other header check in the ROM invalid and on its normal
# path.  The stub at offset 0x20 raises the clock before anything else runs;
# it is reached only when the boot sector's reset literal points at it,
# which the stock path does not do, so today it is inert and harmless.
EARLY_STUB = bytes.fromhex(
    "a0ffffffffffffffffffffffffffffff"   # 0x00  status byte, rest empty
    "ffffffffffffffffffffffffffffffff"   # 0x10
    "044805490860054880470548004700bf"   # 0x20  the stub itself
    "00bfffff3412dec000e90020ad581000"   # 0x30  marker, RAM word, ROM clock
    "41304000ffffffffffffffffffffffff"   # 0x40  0x00403041, the stock path
)


def symbol(name):
    """Read one symbol address out of the built ELF."""
    try:
        nm = subprocess.run(["arm-none-eabi-nm", ELF],
                            capture_output=True, text=True, check=True).stdout
    except (OSError, subprocess.CalledProcessError):
        sys.exit("arm-none-eabi-nm failed -- is the ARM toolchain on PATH,\n"
                 "and has the firmware been built with"
                 " 'make -C src/doom doom'?")
    for line in nm.splitlines():
        part = line.split()
        if len(part) == 3 and part[2] == name:
            return int(part[0], 16)
    sys.exit("%s not found in %s" % (name, ELF))


def stock_sector(f):
    """The untouched hook sector: from the backup, or read it once.

    Read straight from a scale that already runs this firmware, the sector
    would come back with our own trampoline in it -- and then the only copy
    of the stock bytes would be gone.  So the backup is written exactly
    once, and a scale that looks already patched without one is refused
    rather than guessed at.
    """
    keep = os.path.join(BACKUP, "stock_sector_0x2B000.bin")
    if os.path.exists(keep):
        return bytearray(open(keep, "rb").read())

    sector = bytearray(f.read(SECTOR, 0x1000))
    off = HOOK_ADDR - 0x00400000 - SECTOR
    if sector[off:off + 4] == TRAMPOLINE:
        sys.exit("This scale already carries a trampoline, but there is no\n"
                 "backup in %s.  Restore it from the backup made on the\n"
                 "first install before flashing again." % BACKUP)
    if sector[off:off + len(SIG_HOOK)] != SIG_HOOK:
        sys.exit("Unexpected stock firmware: the routine at 0x%08X starts\n"
                 "with %s, expected %s.  This installer was built for the\n"
                 "CK865_E1 v002.03 stock image; yours is a different one and\n"
                 "the hook address would land in the wrong place."
                 % (HOOK_ADDR,
                    " ".join("%02X" % b for b in sector[off:off + 6]),
                    " ".join("%02X" % b for b in SIG_HOOK)))
    doff = DELAY_ADDR - 0x00400000 - SECTOR
    if sector[doff:doff + len(SIG_DELAY)] != SIG_DELAY:
        sys.exit("Unexpected stock firmware: the delay at 0x%08X looks"
                 " different." % DELAY_ADDR)
    os.makedirs(BACKUP, exist_ok=True)
    open(keep, "wb").write(bytes(sector))
    print("kept your stock sector in %s" % os.path.relpath(keep, ROOT))
    return sector


def patch(sector, entry):
    """The trampoline, and nothing else.

    There is a second change that looks obvious here and is deliberately
    left out: at 0x0042B75E the stock sets up a 120 ms delay (movs r0,
    #0x78) just before it jumps to us, and shortening it to 2 ms would be
    one byte.  Cold it costs nothing, but the ROM delay counts cycles and
    the core comes out of deep sleep at a fraction of its clock, so it may
    well be seconds on the way back from sleep.

    It has never run on a scale.  The tool it comes from wrote the sector
    to disk before applying that byte, so every hour of bench time went by
    with the delay still in place -- the firmware you get from here is the
    one that was measured, and this installer writes exactly that.  Trying
    the byte is a worthwhile experiment; shipping an untried one to other
    people's scales is not.
    """
    off = HOOK_ADDR - 0x00400000 - SECTOR
    sector[off:off + 4] = TRAMPOLINE
    struct.pack_into("<I", sector, off + 4, entry)
    return sector


def install(a):
    if not os.path.exists(FW):
        sys.exit("%s is missing -- build it first:\n    make -C src/doom doom"
                 % os.path.relpath(FW, ROOT))
    image = open(FW, "rb").read()
    if FW_OFF + len(image) > SETTINGS_OFF:
        sys.exit("The image is %d bytes and would run into the settings page"
                 " at 0x%06X." % (len(image), SETTINGS_OFF))
    entry = symbol("Reset_Handler") | 1

    f = flasher.Flasher("int", speed=a.speed)
    try:
        print("internal flash, jedec = 0x%06X" % f.jedec)
        sector = stock_sector(f)

        print("1/4  stock hook sector back, so the scale stays quiet")
        f.write(SECTOR, bytes(sector))
        print("2/4  firmware, %d bytes at 0x%06X" % (len(image), FW_OFF))
        f.write(FW_OFF, image)
        print("3/4  trampoline 0x%08X -> 0x%08X" % (HOOK_ADDR, entry))
        f.write(SECTOR, bytes(patch(bytearray(sector), entry)))
        print("4/4  boot delay off")
        f.write(0x000000, EARLY_STUB)
    finally:
        f.close()

    if a.data:
        data(a)
    print("\nDone.  Unplug the probe and press the knob.")
    if not a.data:
        print("DOOM needs its game data as well -- see the README, or:")
        print("    python src/tools/install.py --data nor.bin")


def data(a):
    """The DOOM game data, onto the upper half of the external flash.

    The lower 4 MB hold the stock firmware's own resources and are left
    alone, so the scale keeps working as a scale either way.
    """
    if not os.path.exists(a.data):
        sys.exit("%s not found" % a.data)
    blob = open(a.data, "rb").read()
    f = flasher.Flasher("ext", speed=a.speed)
    try:
        print("external flash, jedec = 0x%06X" % f.jedec)
        print("game data, %d bytes at 0x400000 -- this takes a few minutes"
              % len(blob))
        f.write(0x400000, blob)
    finally:
        f.close()


def restore(a):
    keep = os.path.join(BACKUP, "stock_sector_0x2B000.bin")
    if not os.path.exists(keep):
        sys.exit("No backup in %s -- nothing to put back." % BACKUP)
    f = flasher.Flasher("int", speed=a.speed)
    try:
        print("stock hook sector back")
        f.write(SECTOR, open(keep, "rb").read())
        print("boot status byte back to 0xFF")
        f.erase(0x000000, 0x1000)
    finally:
        f.close()
    print("\nThe scale is stock again.  Our image is still sitting at"
          " 0x%06X;\nnothing reaches it any more." % FW_OFF)


def main():
    ap = argparse.ArgumentParser(
        description="Install the DOOM firmware on a CK865BLE scale over SWD.")
    ap.add_argument("--data", metavar="NOR.BIN",
                    help="also write the DOOM game data to the external flash")
    ap.add_argument("--only-data", action="store_true",
                    help="write only the game data, leave the firmware alone")
    ap.add_argument("--restore", action="store_true",
                    help="put the stock firmware back")
    ap.add_argument("--speed", type=int, default=8000, help="SWD kHz")
    a = ap.parse_args()

    if a.restore:
        restore(a)
    elif a.only_data:
        if not a.data:
            sys.exit("--only-data needs --data NOR.BIN")
        data(a)
    else:
        install(a)


if __name__ == "__main__":
    main()
