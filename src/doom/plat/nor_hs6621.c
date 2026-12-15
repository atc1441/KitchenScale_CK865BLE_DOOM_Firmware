/* Storage backend: the scale's external 8 MB P25Q64H on the HS6621's second
 * serial-bus controller (SFB at 0x53000000).
 *
 * The engine only ever reads, and the ROM's flash driver already does that
 * well, so every transfer here is synchronous -- the same shape as the
 * upstream NOR_POLLED=1 build: a queued request completes before
 * nor_read_async() returns, and the tickets are bookkeeping only.
 *
 * The game data lives in the upper half of the chip.  The lower 4 MB belong
 * to the stock firmware's resources and are left untouched, so the scale can
 * always be put back the way it was.
 */
#include "scale.h"
#include "nor.h"
#include "platform.h"

#define GAME_BASE 0x00400000u          /* upper 4 MB: ours */

/* The chip is also readable as memory.
 *
 * The engine pulls a few bytes at a time -- 14,000 reads a second, 18 bytes
 * on average -- and each ROM call costs about 14 us of command, address and
 * DMA setup whatever its size.  That is a fifth of every frame spent on
 * overhead rather than on data.
 *
 * But the controller maps the chip into the address space: a scan of the
 * candidate windows found the volume's own "VAPEDOOM" signature at
 * 0x52400003, which is 0x52000000 plus the 0x400000 the game data starts
 * at (.scratch/xip.py).  So a read can be a load.  Whether it may be is
 * checked at boot rather than assumed: nor_init() reads the same block both
 * ways and only switches over if they agree, byte for byte. */
#define EXT_XIP_BASE 0x52000000u

static uint32_t jedec;
static int next_ticket = 1;
static int xip;                        /* 0 until proven at boot */

static void nor_read_rom(uint32_t phys, void *dst, uint32_t n);

int nor_init(void)
{
    static uint8_t a[64] __attribute__((aligned(16)));
#ifdef NOR_BENCH
    static uint8_t big[256] __attribute__((aligned(16)));
#endif
    const uint8_t *b = (const uint8_t *)(uintptr_t)
                       (EXT_XIP_BASE + GAME_BASE);
    uint32_t i, t, rom_cyc, xip_cyc;
    char msg[96];

    jedec = rom_flash_jedec(SFB_EXT_FLASH, 0) & 0xFFFFFFu;
    if (!jedec || jedec == 0xFFFFFFu) {
        /* Say what came back rather than only that it was wrong: 0 and
         * 0xFFFFFF mean quite different things about the bus. */
        uint32_t again = rom_flash_jedec(SFB_EXT_FLASH, 0) & 0xFFFFFFu;

        plat_fmt(msg, sizeof msg, "nor id %x, again %x",
                 (unsigned)jedec, (unsigned)again);
        rtt_puts(msg);
        rtt_puts("\r\n");
        if (!again || again == 0xFFFFFFu) {
            return -1;
        }
        jedec = again;
    }

    nor_read_rom(0, a, sizeof a);
    xip = 1;
    for (i = 0; i < sizeof a; i++) {
        if (a[i] != b[i]) {
            xip = 0;
            break;
        }
    }

    t = plat_cycles();
    for (i = 0; i < 64u; i++) {
        nor_read_rom(i * 64u, a, sizeof a);
    }
    rom_cyc = plat_cycles() - t;
    t = plat_cycles();
    for (i = 0; i < 64u; i++) {
        const uint32_t *sw = (const uint32_t *)(const void *)(b + i * 64u);
        uint32_t *dw = (uint32_t *)(void *)a;
        uint32_t k;

        for (k = 0; k < sizeof a / 4u; k++) {
            dw[k] = sw[k];
        }
    }
    xip_cyc = plat_cycles() - t;

    /* The window is correct but not quick: nothing caches it and every load
     * becomes its own transaction, which measured twelve times the cost of
     * the ROM's DMA read.  So the choice is made by the clock, not by the
     * fact that it works -- and on this chip the ROM wins. */
    if (xip && xip_cyc >= rom_cyc) {
        xip = 0;
    }

#ifdef NOR_BENCH
    /* What a small read costs, by size and by ROM entry point.  The engine
     * asks for 17 bytes on average 14,000 times a second, so the fixed part
     * of a read is worth more than its bandwidth: if the plain 0x03 read
     * has a lighter setup than the quad DMA, small reads belong there even
     * though its data phase is four times slower. */
    {
        static const uint32_t sizes[3] = { 16u, 32u, 256u };
        uint32_t k;

        for (k = 0; k < 3u; k++) {
            uint32_t sz = sizes[k], q, p3;

            t = plat_cycles();
            for (i = 0; i < 64u; i++) {
                rom_flash_quad(SFB_EXT_FLASH, 0, GAME_BASE + i * 512u,
                               big, sz);
            }
            q = (plat_cycles() - t) / 64u;
            t = plat_cycles();
            for (i = 0; i < 64u; i++) {
                rom_flash_read03(SFB_EXT_FLASH, 0, GAME_BASE + i * 512u,
                                 big, sz);
            }
            p3 = (plat_cycles() - t) / 64u;
            plat_fmt(msg, sizeof msg,
                     "nor %u B: quad %u cyc, read03 %u cyc",
                     (unsigned)sz, (unsigned)q, (unsigned)p3);
            rtt_puts(msg);
            rtt_puts("\r\n");
        }
    }

    /* Cycles against the clock.
     *
     * The cycle counter stops when the core sleeps, and the sampling
     * profiler puts far more of a frame inside the ROM's flash code than
     * those cycles admit.  If a read waits in a low-power state, DWT
     * undercounts it and the honest figure is this one: real milliseconds
     * for a known number of reads. */
    {
        uint32_t ms0 = plat_ms(), c0 = plat_cycles(), ms1, c1;

        for (i = 0; i < 4000u; i++) {
            rom_flash_quad(SFB_EXT_FLASH, 0, GAME_BASE + (i & 255u) * 512u,
                           big, 16u);
        }
        c1 = plat_cycles() - c0;
        ms1 = plat_ms() - ms0;
        plat_fmt(msg, sizeof msg,
                 "nor 4000x16 B: %u cyc (%u us) but %u ms on the clock",
                 (unsigned)c1, (unsigned)(c1 / 64u), (unsigned)ms1);
        rtt_puts(msg);
        rtt_puts("\r\n");
    }
#endif  /* NOR_BENCH */
    plat_fmt(msg, sizeof msg, "nor xip %s, 64x64 B: rom %u cyc, mapped %u cyc",
             xip ? "in use" : "matches but slower, keeping the ROM driver",
             (unsigned)rom_cyc, (unsigned)xip_cyc);
    rtt_puts(msg);
    rtt_puts("\r\n");
    return 0;
}

uint32_t nor_jedec(void)
{
    return jedec;
}

uint8_t nor_status(uint8_t cmd)
{
    (void)cmd;
    return 0;
}

/* The ROM's quad read has three rules, and breaking any of them stops the
 * chip in a ROM assert rather than returning an error:
 *   sf.c        (length & 15) == 0          sf_read_fast_quad_naked_dma
 *   sf.c        ((uint32_t)data & 15) == 0  same place, one line on
 *   sf_base.c   ((uint32_t)data & 3) == 0   sfb_write_dma_ex
 * The engine asks for arbitrary offsets, lengths and destinations, so
 * anything that does not satisfy all three goes through this buffer. */
static uint8_t bounce[256] __attribute__((aligned(16)));


/* Profile: the engine pulls texture columns from this chip while it renders,
 * so how much of a frame is spent waiting for flash is a number worth
 * having rather than guessing.  Read and cleared by nor_prof(). */
static uint32_t pf_calls, pf_bytes, pf_cyc, pf_small, pf_hit, pf_fill;

void nor_prof(uint32_t *calls, uint32_t *bytes, uint32_t *cycles,
              uint32_t *small, uint32_t *hits, uint32_t *fills)
{
    *calls = pf_calls; *bytes = pf_bytes; *cycles = pf_cyc; *small = pf_small;
    *hits = pf_hit; *fills = pf_fill;
    pf_calls = pf_bytes = pf_cyc = pf_small = pf_hit = pf_fill = 0;
}

void nor_read(uint32_t phys, void *dst, uint32_t n)
{
    uint32_t t0 = plat_cycles();

    pf_calls++;
    pf_bytes += n;
    if (n <= 64u) {
        pf_small++;
    }
    if (phys + n > NOR_SIZE) {
        plat_panic("nor_read out of range");
    }
    /* A read cache was tried here and removed: two 256-byte lines gave a
     * 39 % hit rate, which sounds respectable until the arithmetic is done.
     * A 17-byte ROM read costs about 10 us, a 256-byte fill about 25, so a
     * line only pays after roughly three hits -- it got 0.6, read 2 MB a
     * second off the chip and cost 13 % of the frame rate.  What reaches
     * this layer is already the misses of the engine's own record cache,
     * and those are scattered.  Measured, not assumed; see notes/09. */
    if (xip) {
        const uint8_t *s = (const uint8_t *)(uintptr_t)
                           (EXT_XIP_BASE + GAME_BASE + phys);
        uint8_t *d = (uint8_t *)dst;

        /* Word at a time where both ends allow it; the engine asks for
         * odd lengths at odd addresses often enough to need the rest. */
        if ((((uintptr_t)d | (uintptr_t)s) & 3u) == 0u) {
            uint32_t *dw = (uint32_t *)(void *)d;
            const uint32_t *sw = (const uint32_t *)(const void *)s;

            while (n >= 16u) {
                dw[0] = sw[0]; dw[1] = sw[1];
                dw[2] = sw[2]; dw[3] = sw[3];
                dw += 4; sw += 4; n -= 16u;
            }
            while (n >= 4u) {
                *dw++ = *sw++;
                n -= 4u;
            }
            d = (uint8_t *)(void *)dw;
            s = (const uint8_t *)(const void *)sw;
        }
        while (n--) {
            *d++ = *s++;
        }
        pf_cyc += plat_cycles() - t0;
        return;
    }
    nor_read_rom(phys, dst, n);
    pf_cyc += plat_cycles() - t0;
}

/* The ROM driver, kept as the fallback and as the yardstick nor_init()
 * measures the mapped window against. */
static void nor_read_rom(uint32_t phys, void *dst, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    uint32_t a = GAME_BASE + phys;

    if (((uintptr_t)d & 15u) == 0u) {
        uint32_t bulk = n & ~15u;

        if (bulk) {
            rom_flash_read(SFB_EXT_FLASH, a, d, bulk);
            d += bulk;
            a += bulk;
            n -= bulk;
        }
    }
    while (n) {
        uint32_t want = n > sizeof bounce ? sizeof bounce : n;
        uint32_t len = (want + 15u) & ~15u;   /* round up for the ROM */
        uint32_t i;

        if (len > sizeof bounce) {
            len = sizeof bounce;
            want = len;
        }
        rom_flash_read(SFB_EXT_FLASH, a, bounce, len);
        for (i = 0; i < want; i++) {
            d[i] = bounce[i];
        }
        d += want;
        a += want;
        n -= want;
    }
}

int nor_read_async(uint32_t phys, void *dst, uint32_t n, int prio)
{
    (void)prio;
    nor_read(phys, dst, n);
    if (++next_ticket <= 0) {
        next_ticket = 1;
    }
    return next_ticket;
}

bool nor_done(int ticket)
{
    (void)ticket;
    return true;
}

void nor_wait(int ticket)
{
    (void)ticket;
}

void nor_wait_all(void)
{
}

/* Column reads: the engine uses these to pull one texture column at a time
 * while it renders.  Synchronous here as well. */
static uint8_t *col_dst;

int nor_col_start(uint32_t phys, void *dst, uint32_t n)
{
    col_dst = (uint8_t *)dst;
    nor_read(phys, dst, n);
    return 0;
}

void nor_col_wait(void)
{
    col_dst = 0;
}

/* Writes: the engine only writes save games, which this build does not keep
 * (settings_save returns an error too), so these report failure rather than
 * touching the chip.  Erasing the game area by accident would mean another
 * eight-minute reflash of DOOM.DAT. */
volatile struct nor_stats nor_stats;

int nor_erase(uint32_t phys, unsigned cmd)
{
    (void)phys; (void)cmd;
    return -1;
}

int nor_program(uint32_t phys, const void *src, uint32_t n)
{
    (void)phys; (void)src; (void)n;
    return -1;
}

void nor_recover(void)
{
}
