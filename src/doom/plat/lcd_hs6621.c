/* Display backend: the port's lcd.h and its pump, on the scale's panel.
 *
 * The panel driver itself is the one the menu firmware uses (src/fw/lcd.c,
 * reached here under panel_* names, see fw_rename.h): the HS6621 drives the
 * glass through its third serial-bus controller, not SPI, and getting that
 * path to carry pixels was most of the reverse engineering (notes/07).
 *
 * The upstream pump streams 8-bit palette indices with DMA and converts them
 * through a LUT in the transfer interrupt.  Here the conversion happens on
 * the CPU and each column is handed to panel_column(), which is what the
 * upstream NOR/LCD polled build does too: pump_submit() returns with the
 * column already on the glass, so pump_sync() and pump_pending() have
 * nothing left to wait for.
 */
#include "scale.h"
#include "lcd.h"
#include "platform.h"
#include "../../fw/store.h"

/* panel_* and board_* come from hs6621.h above. */

#define COL_MAX 240                    /* tallest column we ever stream */

uint16_t pump_lut[256] __attribute__((aligned(4)));
volatile struct pump_stats pump_stats;

static int profile_now, flipped;
static int frame_drawn;          /* the border around the 3D view */
/* Word aligned: the ROM's DMA transfer asserts on anything else and stops
 * the chip dead in a spin loop (notes/07). */
static uint16_t colbuf[COL_MAX] __attribute__((aligned(4)));

/* ---- frame profile ----
 * One line a second over RTT.  Without it every "this should be faster" is a
 * guess; with it the two halves of a frame can be told apart: turning
 * palette indices into RGB565, and getting those pixels onto the glass.
 */
#ifndef LCD_PROFILE
#define LCD_PROFILE 1
#endif

#if LCD_PROFILE
#define CYC_PER_US 64u                 /* measured, see PLAT_HS6621_HZ */

static uint32_t pf_frames, pf_cols, pf_cvt, pf_win, pf_px, pf_t0;

/* The DWT cycle counter (plat_hs6621.c): free running and 32 bit, so a span
 * is a plain subtraction.  SysTick cannot do this job -- it counts down and
 * reloads every millisecond, which silently truncates anything longer. */
static inline uint32_t cyc(void) { return plat_cycles(); }
static inline uint32_t cyc_since(uint32_t t) { return plat_cycles() - t; }

void nor_prof(uint32_t *calls, uint32_t *bytes, uint32_t *cycles,
              uint32_t *small, uint32_t *hits, uint32_t *fills);

static void pf_report(void)
{
    uint32_t ms = plat_ms(), dt = ms - pf_t0;
    uint32_t nc, nb, ncyc, ns, nh, nf;
    char b[160];

    pf_frames++;
    if (dt < 1000u) {
        return;
    }
    nor_prof(&nc, &nb, &ncyc, &ns, &nh, &nf);
    plat_fmt(b, sizeof b,
             "prof %u frames / %u ms, %u cols: cvt %u ms, win %u ms, px %u ms"
             ", nor %u ms / %u reads (%u small) / %u KiB / %u hit %u fill",
             (unsigned)pf_frames, (unsigned)dt, (unsigned)pf_cols,
             (unsigned)(pf_cvt / (CYC_PER_US * 1000u)),
             (unsigned)(pf_win / (CYC_PER_US * 1000u)),
             (unsigned)(pf_px / (CYC_PER_US * 1000u)),
             (unsigned)(ncyc / (CYC_PER_US * 1000u)),
             (unsigned)nc, (unsigned)ns, (unsigned)(nb / 1024u),
             (unsigned)nh, (unsigned)nf);
    rtt_puts(b);
    rtt_puts("\r\n");
#ifndef LCD_NO_SAMPLES
    {
        void prof_dump(void);

        prof_dump();                   /* where the rest of the frame went */
    }
#endif
    pf_frames = pf_cols = pf_cvt = pf_win = pf_px = 0;
    pf_t0 = ms;
}
#endif

/* ---- init ---- */

void lcd_init(int profile)
{
    profile_now = profile;
    panel_init();
#ifndef LCD_SKIP_CLEAR
    lcd_fill(0, 0, LCD_W - 1, LCD_H - 1, 0);
#else
    lcd_fill(0, 0, 31, 31, 0);   /* bring-up: a small rectangle only */
#endif
}

int lcd_profile(void)
{
    return profile_now;
}

void lcd_flip(int flip)
{
    flipped = flip ? 1 : 0;
    /* Column-major addressing (panel_set_order): 0x40 is the upright,
     * unmirrored picture and 0x80 the same turned by 180 degrees; see
     * src/fw/lcd.c for why it is not 0xC0. */
    panel_set_madctl(flipped ? 0x80 : 0x40);
}

int lcd_flipped(void)
{
    return flipped;
}

void lcd_backlight(int on)
{
    board_backlight_level(on ? store_hell() : 0u);
}

void lcd_recover(void)
{
    /* Nothing to unwind: no DMA of ours is ever in flight. */
}

/* ---- polled drawing ----
 * The port hands pixels over column-major, the panel takes them row-major,
 * so a window is collected one column at a time and flushed per column. */

static int win_x0, win_y0, win_x1, win_y1, cur_x, cur_n, win_first;

static void flush(void)
{
    if (cur_n) {
        panel_pixels(colbuf, (uint32_t)cur_n * 2u, win_first);
        win_first = 0;
        cur_n = 0;
    }
}

void lcd_begin(int x0, int y0, int x1, int y1)
{
    win_x0 = x0; win_y0 = y0; win_x1 = x1; win_y1 = y1;
    cur_x = x0; cur_n = 0; win_first = 1;
    if (y1 - y0 + 1 > COL_MAX) {
        plat_panic("lcd_begin: column too tall");
    }
    /* One window for the whole rectangle: the panel's counter runs down a
     * screen column and on to the next by itself (panel_set_order), which
     * is the order the port pushes pixels in. */
    panel_window((uint16_t)x0, (uint16_t)y0, (uint16_t)x1, (uint16_t)y1);
}

void lcd_push(uint16_t c)
{
    colbuf[cur_n++] = c;
    if (cur_n == COL_MAX) {
        flush();
    }
}

void lcd_push_n(const uint16_t *px, uint32_t n)
{
    while (n--) {
        lcd_push(*px++);
    }
}

void lcd_end(void)
{
    flush();
}

void lcd_fill(int x0, int y0, int x1, int y1, uint16_t c)
{
    if (x0 <= 0 && y0 <= 0 && x1 >= LCD_W - 1 && y1 >= LCD_H - 1) {
        frame_drawn = 0;               /* the border went with it */
    }
    panel_rect(x0, y0, x1, y1, c);
}

/* lcd_text() comes from upstream/platform/text.c, which draws through
 * lcd_begin/lcd_push above. */

/* ---- pump ---- */

static int pump_x0, pump_x1, pump_y0, pump_y1, pump_h, pump_dbl, pump_x;
static int pump_rep;                   /* how often one column goes out */
static int pump_first, pump_out_h, pump_skip;

/* ---- half size ----
 *
 * The whole of DOOM's output -- the 3D view, the HUD line and the status
 * bar, 320x240 of it -- is drawn at half size in the middle of the
 * panel, inside a border that is painted once.
 *
 * It is done here and not in the engine on purpose.  Shrinking the
 * engine's own view was tried and measured: the renderer costs about
 * 0.55 ms per column and hardly anything per row, so halving the rows
 * saved 9 ms of display and 1 ms of drawing, while cropping the picture.
 * Scaling in the display layer keeps the full picture, costs the engine
 * nothing, and still takes the display from 18 ms a frame to under 5.
 *
 * The engine renders 160 columns in low detail and expects each to be
 * shown twice; at half size each one becomes exactly one column, so the
 * doubling simply falls away.  Rows are taken every other one.
 */
/* Half-size output: measured and switched off again.
 *
 * Scaling DOOM's whole 320x240 output into a 160x120 block in the middle
 * took the display from 15.0 ms a frame to 5.2 -- but the frame rate only
 * went from 5.23 to 5.42, because the display is a twentieth of a frame
 * and the renderer is the rest.  Not worth a picture at a quarter of the
 * area, so the full size is the default; set LCD_HALF=1 to get it back. */
#ifndef LCD_HALF
#define LCD_HALF 0
#endif

#if LCD_HALF
#define HALF_X0 80u                    /* (320 - 320/2) / 2 */
#define HALF_Y0 60u                    /* (240 - 240/2) / 2 */
#define HALF_W  160
#define HALF_H  120
static int half_x(int x) { return (int)HALF_X0 + x / 2; }
static int half_y(int y) { return (int)HALF_Y0 + y / 2; }
#else
#define HALF_X0 0u
#define HALF_Y0 0u
#define HALF_W  LCD_W
#define HALF_H  LCD_H
static int half_x(int x) { return x; }
static int half_y(int y) { return y; }
#endif

/* The frame around the 3D view.
 *
 * The view is a 320x100 strip in the middle of a 240-row panel now, so
 * the space around it would otherwise be whatever was there before.  A
 * pair of rules top and bottom, drawn once, turns the gap into a border
 * -- and since only the strip is refreshed, the rest stays put. */
static void draw_frame(void)
{
    const uint16_t edge = 0x39E7;      /* dim grey  */
    const uint16_t glow = 0x7BEF;      /* lighter   */
    int x0 = (int)HALF_X0, y0 = (int)HALF_Y0;
    int x1 = x0 + HALF_W - 1, y1 = y0 + HALF_H - 1;

#ifdef LCD_HALF_PROBE
    panel_rect(0, 0, LCD_W - 1, LCD_H - 1, 0xF800);   /* red: the panel */
    panel_rect(x0, y0, x1, y1, 0x001F);               /* blue: the picture */
#else
    panel_rect(0, 0, LCD_W - 1, LCD_H - 1, 0x0000);
#endif
    panel_rect(x0 - 4, y0 - 4, x1 + 4, y0 - 3, edge);
    panel_rect(x0 - 4, y1 + 3, x1 + 4, y1 + 4, edge);
    panel_rect(x0 - 4, y0 - 4, x0 - 3, y1 + 4, edge);
    panel_rect(x1 + 3, y0 - 4, x1 + 4, y1 + 4, edge);
    panel_rect(x0 - 2, y0 - 2, x1 + 2, y0 - 1, glow);
    panel_rect(x0 - 2, y1 + 1, x1 + 2, y1 + 2, glow);
    panel_rect(x0 - 2, y0 - 2, x0 - 1, y1 + 2, glow);
    panel_rect(x1 + 1, y0 - 2, x1 + 2, y1 + 2, glow);
}

void pump_begin(int x0, int x1, int y0, int y1, int flags)
{
    pump_h = y1 - y0 + 1;
    if (pump_h <= 0 || pump_h > COL_MAX || (pump_h & 3)) {
        plat_panic("pump_begin: bad height");
    }
    pump_x0 = x0; pump_x1 = x1; pump_y0 = y0; pump_y1 = y1;
#if LCD_HALF
    pump_out_h = (pump_h + 1) / 2;
#else
    pump_out_h = pump_h;
#endif
    pump_dbl = (flags & PUMP_DOUBLE) ? 1 : 0;
    /* Quarter detail sends the same column four times: the engine then
     * renders 80 columns instead of 160 and the panel still sees 320. */
    pump_rep = (flags & PUMP_QUAD) ? 4 : (pump_dbl ? 2 : 1);
    pump_x = x0;
    pump_first = 1;
    pump_skip = 0;
    /* Ein Bild lang mitschreiben, wenn jemand darum gebeten hat.
     *
     * Im Spiel gibt es kein "alles neu zeichnen" -- also wird genau ein
     * Durchlauf der Pumpe mitgenommen.  Was in diesem Bild nicht neu
     * gemalt wird (der Rand, eine ruhige Statusleiste), fehlt dann auf
     * dem Abzug; der Rechner behaelt darum das vorige Bild und malt nur
     * darueber. */
    if (plat_schnapp_wunsch) {
        plat_schnapp_wunsch = 0;
        lcd_schnappschuss(1);
    }
    if (LCD_HALF && !frame_drawn && x0 == 0 && y0 == 0) {
        frame_drawn = 1;               /* once, around the whole output */
        draw_frame();
    }
    {   /* Say once what the panel is actually set to: the picture came out
         * turned ninety degrees while the code believed it had switched. */
        static int said;

        if (!said) {
            char b[64];

            said = 1;
            plat_fmt(b, sizeof b,
                     "pump %d..%d,%d..%d -> %d..%d,%d..%d dbl %d",
                     x0, x1, y0, y1, half_x(x0), half_x(x1),
                     half_y(y0), half_y(y1), pump_dbl);
            rtt_puts(b);
            rtt_puts("\r\n");
        }
    }
#if LCD_PROFILE
    {
        uint32_t t = cyc();
#endif
    panel_window((uint16_t)half_x(x0), (uint16_t)half_y(y0),
                 (uint16_t)half_x(x1), (uint16_t)half_y(y1));
#if LCD_PROFILE
        pf_win += cyc_since(t);
    }
#endif
}

static void pump_again(void);

static void pump_one(const uint8_t *col)
{
    int i;
#if LCD_PROFILE
    uint32_t t = cyc();
#endif

#if LCD_HALF
    for (i = 0; i < pump_out_h; i++) {
        colbuf[i] = pump_lut[col[i * 2]];   /* every other row */
    }
#else
    for (i = 0; i < pump_out_h; i++) {
        colbuf[i] = pump_lut[col[i]];
    }
#endif
#if LCD_PROFILE
    pf_cvt += cyc_since(t);
    t = cyc();
#endif
    /* No window here: pump_begin() opened one for the whole view and the
     * panel's counter carries on by itself.  The first transfer starts the
     * stream with RAMWR, every one after it continues with RAMWRC -- a
     * second RAMWR would rewind to the top left corner. */
    panel_pixels(colbuf, (uint32_t)pump_out_h * 2u, pump_first);
    pump_first = 0;
#if LCD_PROFILE
    pf_px += cyc_since(t);
    pf_cols++;
#endif
    if (++pump_x > pump_x1) {
        pump_x = pump_x0;
    }
    pump_stats.fills++;
}

/* The column already in colbuf, once more. */
static void pump_again(void)
{
#if LCD_PROFILE
    uint32_t t = cyc();
#endif
    panel_pixels(colbuf, (uint32_t)pump_h * 2u, pump_first);
    pump_first = 0;
#if LCD_PROFILE
    pf_px += cyc_since(t);
    pf_cols++;
#endif
    if (++pump_x > pump_x1) {
        pump_x = pump_x0;
    }
    pump_stats.fills++;
}

void pump_submit(const uint8_t *cols, int ncols)
{
    int i;

    for (i = 0; i < ncols; i++) {
        /* At half size a doubled column is exactly one output column, so
         * the doubling falls away.  Without it, every other column is
         * dropped instead. */
#if LCD_HALF
        if (!pump_dbl && (pump_skip ^= 1) == 0) {
            continue;
        }
        pump_one(cols + (uint32_t)i * (uint32_t)pump_h);
#else
        {
            int r;

            pump_one(cols + (uint32_t)i * (uint32_t)pump_h);
            for (r = 1; r < pump_rep; r++) {
                pump_again();
            }
        }
#endif
    }
}

void pump_sync(int max)
{
    (void)max;                         /* nothing is ever pending */
}

int pump_pending(void)
{
    return 0;
}

void pump_end(void)
{
    pump_x = pump_x0;
    if (lcd_schnappschuss_an()) {
        lcd_schnappschuss(0);
    }
#if LCD_PROFILE
    pf_report();
#endif
}
