/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (C) 2026 Artur Bieniek */

/* Memory map of the DMC-100 app. Included by app.ld and by the overlay links. */

/* Scale variant.  Two things differ from the DMC-100:

   Flash: the image lives in the erased internal flash behind the stock
   application, far roomier than the 101 KB app slot, so every overlay is
   linked resident and there is no loader.

   RAM start: 0x20002000, not the bottom of SRAM.  The stock firmware's
   scatter table loads 0x00000000-0x000018AB, which is the low RAM alias of
   0x20000000, and the mask ROM's interrupt handlers -- the ones this image
   keeps in its vector table to serve the display DMA -- read their state
   from there.  Putting our stack and .bss over it reset the chip on the
   first DMA transfer.

   Stack: 4 KB rather than the meter's 1,536 B.  The scale's panel driver
   goes through the mask ROM, whose calls want more stack than the meter's
   SPI path, and overflowing below 0x20000000 shows up as a reset loop
   rather than a fault.

   RAM: the HS6621 has 56 KB below the mask ROM's own area, against the
   meter's 32 KB.  The extra room goes to the fixed core, which this build
   needs: compiled with gcc rather than clang, and carrying the scale's panel
   driver, it comes to about 13 KB where the meter's fits in 5,728 B.  Every
   plan still fits with room to spare -- FRAME_MAX + CACHE_MAX + ARENA_MIN is
   25,504 B and 41,808 B are left above FRAME_BASE. */
MEMORY
{
    FLASH    (rx)  : ORIGIN = 0x0045B000, LENGTH = 512K
    SETTINGS (r)   : ORIGIN = 0x004DB000, LENGTH = 0x400
    RAM      (rwx) : ORIGIN = 0x20002000, LENGTH = 0xC000
}

/* Stack at the bottom of SRAM, the bootloader's 16 byte pop lands just above it. The DOOM
   firmware links with -Wl,--defsym=STACK_SIZE_OVERRIDE=0x600, which gives 512 B of its stack
   to its fixed core (mk/fw.mk). */
STACK_SIZE = DEFINED(STACK_SIZE_OVERRIDE) ? STACK_SIZE_OVERRIDE : 0x800;

/* Fixed core (.data + .bss) budget: what the stack leaves of the 7,264 B that both take. A
   small app can raise it with -Wl,--defsym=CORE_SIZE_OVERRIDE=<bytes>, which moves FRAME_BASE
   up. */
CORE_SIZE = DEFINED(CORE_SIZE_OVERRIDE) ? CORE_SIZE_OVERRIDE : 7264 - STACK_SIZE;

FRAME_BASE = ORIGIN(RAM) + STACK_SIZE + CORE_SIZE;
RAM_END    = ORIGIN(RAM) + LENGTH(RAM);

/* Per-plan sizes. Overlays link at FRAME_BASE within FRAME_MIN. */
FRAME_MIN = 8368;    /* plan D */
FRAME_MAX = 15208;   /* plan A */
CACHE_MIN = 2336;    /* record cache only */
CACHE_MAX = 6448;    /* record cache and four 32x32 flat slots */
ARENA_MIN = 3848;    /* smallest level arena (E1M8, plan A) */

SETTINGS_PAGE = ORIGIN(SETTINGS);
