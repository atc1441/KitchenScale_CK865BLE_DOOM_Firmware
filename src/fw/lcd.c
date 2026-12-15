/* ST7789 panel on SFB instance 0x55000000.
 *
 * The controller configuration is replayed from the values the stock firmware
 * leaves behind (captured over SWD); the panel init sequence below was
 * recorded live from the stock boot with src/tools/trace_lcd.py.
 */
#include "hs6621.h"
#include "font_aa.h"
#include "rtt.h"

/* Der Bildabzug: was auf dem Glas steht, ohne Kamera.
 *
 * Jeder Punkt, der je auf dem Panel landet, geht durch lcd_window() und
 * lcd_pixels() -- die Oberflaeche der Waage ebenso wie die Pumpe des
 * Spiels, die beide als panel_* aufruft (plat/fw_rename.h).  Eine
 * einzige Stelle also, an der mitgeschrieben werden kann.
 *
 * Mitgeschrieben wird in den Binaerkanal des RTT, und der blockiert,
 * wenn er voll ist: das Bild wird dadurch langsam gemalt, aber
 * vollstaendig uebertragen.  Langsam ist beim Abfotografieren kein
 * Fehler, und der Abzug zeigt genau die Punkte, die das Panel bekommt
 * -- nicht die, von denen der Rechner glaubt, sie waeren gezeichnet
 * worden.  Genau darin liegt der Wert: ein Fehler im Treiber faellt
 * einem nachgerechneten Bild nie auf.
 *
 * Satzformat (klein-endisch):
 *   'W' x0 y0 x1 y1 spaltenweise   je 2 Byte, das letzte 1 Byte
 *   'P' n <n Byte Punkte>          n als 2 Byte
 *   'E'                            Ende des Abzugs
 */
static uint8_t schnapp;

void lcd_schnappschuss(int an)
{
    uint8_t e = 'E';

    if (!an && schnapp) {
        rtt_bin(&e, 1u);
    }
    schnapp = (uint8_t)(an != 0);
}

int lcd_schnappschuss_an(void) { return schnapp; }

/* SFB register image for the LCD instance, as configured by the stock
 * firmware. Offsets that are status or FIFO are skipped. */
static const struct { uint8_t off; uint32_t val; } lcd_sfb_regs[] = {
    { 0x0C, 0x01400100 },   /* 0x0140 = 320 */
    { 0x18, 0x00112129 },
    { 0x24, 0x00003B3B },
    { 0x28, 0x002D2002 },
    { 0x2C, 0x02050200 },
    { 0x30, 0x00000004 },
    { 0x34, 0x02050200 },
    { 0x3C, 0x00000003 },
    { 0x40, 0x00000008 },
    { 0x4C, 0x50000000 },
};

/* Recorded from the stock firmware, byte for byte. */
static uint8_t g_madctl = 0x70;   /* as the stock firmware sets it */

static const uint8_t init_seq[] = {
    /* cmd, len, data... */
    0x11, 0,
    0x36, 1, 0x70,
    0x3A, 1, 0x55,
    0xB2, 5, 0x0C, 0x0C, 0x00, 0x33, 0x33,
    0xB7, 1, 0x56,
    0xBB, 1, 0x1D,
    0xC0, 1, 0x2C,
    0xC2, 1, 0x01,
    0xC3, 1, 0x0F,
    0xC4, 1, 0x20,
    0xC6, 1, 0x01,
    0xD0, 2, 0xA4, 0xA1,
    0xD6, 1, 0xA1,
    0xE0, 14, 0xF0, 0x01, 0x07, 0x06, 0x06, 0x15, 0x32,
              0x44, 0x49, 0x38, 0x14, 0x15, 0x2D, 0x34,
    0xE1, 14, 0xF0, 0x0A, 0x0E, 0x0D, 0x0B, 0x06, 0x32,
              0x33, 0x49, 0x35, 0x12, 0x12, 0x2A, 0x32,
    0x21, 0,
    0x29, 0,
    0xFF            /* terminator */
};

/* LCD_USE_DMA=1 selects the interrupt-driven ROM path (only valid while the
 * stock firmware is resident, e.g. during the SRAM bring-up test). */
#ifndef LCD_SKIP_INIT
#define LCD_SKIP_INIT 0
#endif

#ifndef LCD_POLLED
#ifdef CHAIN_LOADED
#define LCD_POLLED 1
#else
#define LCD_POLLED 0
#endif
#endif

#ifndef LCD_USE_DMA
#define LCD_USE_DMA 0
#endif

/* The ROM asserts ((uint32_t)param->data & 3) == 0 (sf_base.c:543), so every
 * buffer handed to a transfer must be 4-byte aligned. */
static uint8_t cmd_buf[64] __attribute__((aligned(4)));

/* Panel line parameters. cfg[1] -> bits 22:21, cfg[2] -> bits 20:18,
 * cfg[3] -> bits 17:16 of the controller's per-line register at +0x28.
 * A plain store is not enough: it only becomes active once the ROM commits
 * it. This is a faithful port of the stock routine at 0x0042B69C. */
static void lcd_line_config(const uint8_t cfg[4])
{
    volatile uint32_t *reg = (volatile uint32_t *)(uintptr_t)(SFB_LCD + 0x28);
    uint32_t v;

    v  = ((uint32_t)cfg[1] << 21) & 0x600000u;
    v |= ((uint32_t)cfg[2] << 18) & 0x1C0000u;
    v |= ((uint32_t)cfg[3] << 16) & 0x030000u;
    v  = (v & 0x7F0000u) | (*reg & ~0x7F0000u);
    *reg = v;
    rom_sfb_commit(SFB_LCD, 0, *reg);
    REG32(SFB_LCD + 0x44) &= ~0x80000000u;
}

/* Exactly what the stock firmware passes, read out of its RAM at
 * 0x200019E4 (panel) and 0x200019F4 (controller). */
static const uint8_t cfg_panel[4] = { 0x00, 0x01, 0x03, 0x01 };
/* sfb_config's struct: { uint32 clock; uint8 b4; uint8 b5; uint8 b6; }.
 * A clock below 0x100 is taken as the divider itself.  The values below are
 * read back out of the running controller rather than guessed: the stock
 * firmware leaves +0x28 = 0x002D2002, whose low bits give divider 2 and
 * b4 = 2, and +0x2C bit 0 = 0 gives b6 = 0.  (The struct the app passes lives
 * in RAM and is shared with other users, so it cannot be copied verbatim.) */
/* Divider: the stock app runs this bus at source/2, but it also raises the
 * system clock in its main() first.  Chain-loaded we start before that, so
 * the same divider yields twice the bit rate and the panel returns garbage
 * (a uniform blue screen).  Register +0x18 reads exactly double the stock's
 * value when that happens -- a useful tell.  CHAIN_LOADED therefore divides
 * by 4. */
/* LCD_FAST_BUS halves the divider again.  The panel bus carries 98 % of its
 * theoretical bytes already (measured: 400 bytes a column in 100 us at
 * divider 2, which is 32 MHz off a 64 MHz core), so the pixel half of a
 * frame can only get faster by clocking it harder.  Whether the glass
 * tolerates it is a question for the camera, not for the datasheet -- the
 * ST7789 sheet asks for 15 MHz and it already runs at 32. */
#ifdef CHAIN_LOADED
#define LCD_CLK_DIV 0x04
#elif defined(LCD_FAST_BUS)
#define LCD_CLK_DIV 0x01
#else
#define LCD_CLK_DIV 0x02
#endif

static const uint8_t cfg_ctrl[8] = {
    LCD_CLK_DIV, 0x00, 0x00, 0x00,
    0x02,                     /* b4 */
    0x00,                     /* b5 */
    0x00,                     /* b6 */
    0x00,
};

/* Command transfer, ported from the stock routine at 0x0042BF88.
 *
 * Which branch applies depends on the panel's line parameter cfg[2]; ours is
 * 3, which selects the branch that
 *   - reverses the payload bytes inside each 4-byte group,
 *   - drives the line parameters as {_, cfg[1], cfg[2], 2}, and
 *   - sends it through the same transfer the pixels use.
 * Commands without a payload take the other branch, which uses the ROM's
 * command transfer at 0x0010A104 and line parameters {_, 0, cfg[2], 0}.
 *
 * Getting this wrong is quiet: the controller accepts the command, the pixel
 * stream still appears, but CASET/RASET never reach the panel -- so every
 * draw lands wherever the previous window left off.
 */
void lcd_cmd(uint8_t cmd, const void *data, uint32_t len)
{
    static uint8_t swapped[0x40] __attribute__((aligned(4)));
    const uint8_t *src = (const uint8_t *)data;
    uint8_t cfg[4];
    sfb_req_t req;
    uint32_t saved, busy, i;

    req.cmd_addr = (uint32_t)cmd << 24;
    req.rsvd = 0;
    req.cmd_bits = 8;
    req.pad[0] = req.pad[1] = req.pad[2] = 0;

    cfg[0] = cfg_panel[0];
    if (len != 0 && len <= sizeof(swapped)) {
        for (i = 0; i < sizeof(swapped); i++) {
            swapped[i] = 0;
        }
        for (i = 0; i < len; i++) {
            swapped[(i & ~3u) + (3u - (i & 3u))] = src[i];
        }
        cfg[1] = cfg_panel[1];
        cfg[2] = cfg_panel[2];
        cfg[3] = 2;
        req.buf = swapped;
        req.len = len;
    } else {
        cfg[1] = 0;
        cfg[2] = cfg_panel[2];
        cfg[3] = 0;
        req.buf = (void *)src;
        req.len = len;
    }

    lcd_line_config(cfg);
    saved = rom_sfb_save(SFB_LCD, 0);
    busy = rom_sfb_busy(SFB_LCD);
    if (busy) {
        rom_sfb_release(SFB_LCD, 0);
    }
    if (len != 0 && len <= sizeof(swapped)) {
#if LCD_POLLED
        /* Chain-loaded we own the vector table, and the DMA completion
         * interrupt belongs to the stock app's handlers, which are gone.
         * The polled transfer needs no interrupt at all. */
        rom_sfb_write(SFB_LCD, 0, &req, 0);
#else
        rom_sfb_write_dma(SFB_LCD, 0, 0, &req);
#endif
    } else {
        rom_sfb_cmd(SFB_LCD, 0, &req);
    }
    rom_sfb_commit(SFB_LCD, 0, saved);
    if (busy) {
        rom_sfb_release(SFB_LCD, busy);
    }
    lcd_line_config(cfg_panel);        /* back to the data phase */
}

void lcd_pixels(const void *px, uint32_t bytes, int first)
{
    if (schnapp && bytes) {
        uint8_t r[3];

        r[0] = 'P';
        r[1] = (uint8_t)bytes;
        r[2] = (uint8_t)(bytes >> 8);
        rtt_bin(r, sizeof r);
        rtt_bin(px, bytes);
    }

#if LCD_POLLED
    /* Chain-loaded there is no DMA interrupt handler, and the polled ROM
     * transfer only carries the short payloads the command path uses.  So
     * pixels go out through exactly that mechanism, 64 bytes at a time:
     * one RAMWR to open the stream and RAMWRC for every chunk after it. */
    const uint8_t *p = (const uint8_t *)px;
    uint32_t left = bytes;
    int start_cmd = first;

    while (left) {
        uint32_t n = left > 64u ? 64u : left;
        lcd_cmd(start_cmd ? 0x2Cu : 0x3Cu, p, n);
        start_cmd = 0;
        p += n;
        left -= n;
    }
#else
    sfb_req_t req;
    req.cmd_addr = (uint32_t)(first ? 0x2Cu : 0x3Cu) << 24;   /* RAMWR/RAMWRC */
    req.rsvd = 0;
    req.cmd_bits = 8;
    req.pad[0] = req.pad[1] = req.pad[2] = 0;
    req.buf = (void *)px;
    req.len = bytes;
    rom_sfb_write_dma(SFB_LCD, 0, 0, &req);
#endif
}

/* Which way the panel's address counter runs.
 *
 * The stock firmware uses MADCTL 0x70: MV set, so the counter walks a
 * screen row and a window has to be opened per column.  DOOM hands its
 * pixels over column by column, which cost two commands (CASET and RASET)
 * for every one of the 320 columns of a frame -- 9 ms, a twentieth of the
 * frame rate, spent telling the panel where the next column goes.
 *
 * Clearing MV turns the counter ninety degrees so that it runs down a
 * screen column instead.  The picture would turn with it, except that the
 * data arriving is column-major in the first place, so the two rotations
 * cancel: with CASET given the y range and RASET the x range, pixel (x, y)
 * lands exactly where it did before.  MADCTL 0x80 is also what the port was
 * written for upstream, which is a good sign rather than a coincidence.
 *
 * One window per frame then, and the stream simply runs on.  Drawing that
 * stages pixels row-major (lcd_text, the fill band) must stay in the stock
 * order, so this is a switch rather than a rewrite: the scale's own menu
 * draws before it is thrown, the game after.
 */
static int colmajor;

void lcd_set_order(int on)
{
    colmajor = on ? 1 : 0;
    /* 0x40 with the axes swapped.
     *
     * The camera sweep (src/tools/madctl_sweep.py) narrowed this to 0xC0,
     * but it was judged on a 3D scene, where a left-right mirror is nearly
     * invisible -- and 0xC0 was mirrored.  It shows in text: at 0x40 the
     * status bar reads "UP A SHOTGUN SHELL" forwards.  With CASET carrying
     * the y range and RASET the x range, MX (0x40) mirrors the screen
     * vertically and MY (0x80) horizontally, so dropping MY is exactly the
     * correction.  The scale's own menu draws row-major and was never
     * affected, which is how the fault was spotted: only DOOM mirrored. */
    lcd_set_madctl(colmajor ? 0x40u : 0x70u);
}

int lcd_colmajor(void) { return colmajor; }

void lcd_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    uint16_t a0 = x0, a1 = x1, b0 = y0, b1 = y1;

    if (colmajor) {                    /* CASET is the vertical axis now */
        a0 = y0; a1 = y1; b0 = x0; b1 = x1;
    }
    cmd_buf[0] = (uint8_t)(a0 >> 8); cmd_buf[1] = (uint8_t)a0;
    cmd_buf[2] = (uint8_t)(a1 >> 8); cmd_buf[3] = (uint8_t)a1;
    lcd_cmd(0x2A, cmd_buf, 4);
    cmd_buf[0] = (uint8_t)(b0 >> 8); cmd_buf[1] = (uint8_t)b0;
    cmd_buf[2] = (uint8_t)(b1 >> 8); cmd_buf[3] = (uint8_t)b1;
    lcd_cmd(0x2B, cmd_buf, 4);
    if (schnapp) {
        uint8_t r[10];

        r[0] = 'W';
        r[1] = (uint8_t)x0; r[2] = (uint8_t)(x0 >> 8);
        r[3] = (uint8_t)y0; r[4] = (uint8_t)(y0 >> 8);
        r[5] = (uint8_t)x1; r[6] = (uint8_t)(x1 >> 8);
        r[7] = (uint8_t)y1; r[8] = (uint8_t)(y1 >> 8);
        r[9] = (uint8_t)colmajor;
        rtt_bin(r, sizeof r);
    }
}

void lcd_set_madctl(uint8_t v)
{
    g_madctl = v;
    cmd_buf[0] = v;
    lcd_cmd(0x36, cmd_buf, 1);
}

uint8_t lcd_madctl(void) { return g_madctl; }

void lcd_init(void)
{
    const uint8_t *p = init_seq;

#if LCD_SKIP_INIT
    lcd_line_config(cfg_panel);
    lcd_window(0, 0, LCD_W - 1, LCD_H - 1);
    return;
#else
    rom_sfb_reset(SFB_LCD);
    rom_sfb_config(SFB_LCD, 0, cfg_ctrl);
    lcd_line_config(cfg_panel);
    rom_sfb_enable(SFB_LCD, 0);

    while (*p != 0xFF) {
        uint8_t cmd = *p++;
        uint8_t len = *p++;
        uint8_t i;
        for (i = 0; i < len; i++) {        /* into the aligned buffer */
            cmd_buf[i] = p[i];
        }
        lcd_cmd(cmd, len ? cmd_buf : 0, len);
        if (cmd == 0x36 && len) {
            g_madctl = p[0];
        }
        p += len;
        if (cmd == 0x11) {
            delay_loops(2000000);          /* SLPOUT wants ~120 ms */
        }
    }
    /* The sequence above has just put MADCTL back to the stock 0x70.  The
     * engine's app_main() calls plat_init() a second time, so without this
     * the panel would address rows again while lcd_window() still swaps
     * the axes -- which is exactly the picture turned ninety degrees that
     * the camera caught. */
    lcd_set_order(colmajor);
    lcd_window(0, 0, LCD_W - 1, LCD_H - 1);
#endif
}

/* One scratch band, reused for every solid fill. */
/* Staging buffer for fills and glyphs.  The DOOM image streams one column
 * at a time and has a tight RAM budget, so it builds with a smaller one. */
#ifndef BAND_ROWS
#define BAND_ROWS 8
#endif
#define BAND_PIX (LCD_W * BAND_ROWS)
/* The ROM's DMA transfer asserts ((uint32_t)param->data & 3) == 0, so this
 * must be word aligned.  A uint16_t array only needs two, and a link that
 * sorts .bss by alignment duly put it on an odd halfword -- which the ROM
 * answers with a chip reset, not an error. */
static uint16_t band[BAND_PIX] __attribute__((aligned(4)));

/* The polled ROM transfer reverses the bytes inside every 4-byte group (the
 * same swap the command path needs).  Pixels therefore have to be stored
 * pre-swapped so that the hardware's swap restores them.  The DMA path does
 * not swap, so this only applies to LCD_POLLED builds. */
/* No swap: the controller delivers the halfword as given.  Checked against
 * the camera -- swapping made a red field come back as blue-cyan, which is
 * exactly 0xF800 read as 0x00F8. */
static inline uint16_t px(uint16_t c) { return c; }

void lcd_rect(int x0, int y0, int x1, int y1, uint16_t colour)
{
    uint32_t total, i;
    uint16_t raw = px(colour);
    int first = 1;

    if (x0 > x1 || y0 > y1) {
        return;
    }
    total = (uint32_t)(x1 - x0 + 1) * (uint32_t)(y1 - y0 + 1);
    for (i = 0; i < BAND_PIX; i++) {
        band[i] = raw;
    }
    lcd_window((uint16_t)x0, (uint16_t)y0, (uint16_t)x1, (uint16_t)y1);
    while (total) {
        uint32_t n = total > BAND_PIX ? BAND_PIX : total;
        wdt_kick();
        lcd_pixels(band, n * 2, first);
        first = 0;
        total -= n;
    }
}

extern const uint8_t font8x8[95][8];

/* One glyph at a time into the scratch band, then one windowed transfer.
 * A 8*scale square always fits: the band holds 320*8 pixels. */
int lcd_text(int x, int y, const char *s, uint16_t fg, uint16_t bg, int scale)
{
    uint16_t f = px(fg), b = px(bg);

    if (scale < 1) {
        scale = 1;
    }
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        const uint8_t *g;
        int row, col, sy, sx, n = 8 * scale;

        if (c < 32 || c > 126) {
            c = '?';
        }
        g = font8x8[c - 32];
        if (x + n > LCD_W) {
            break;
        }
        /* One font row at a time, not the whole glyph.
         *
         * The band buffer holds LCD_W * BAND_ROWS pixels, and this image
         * builds it with BAND_ROWS = 4, so 1,280.  A whole glyph at
         * scale 5 is 1,600 and ran straight past the end -- which is why
         * text above scale 4 lost characters (and quietly scribbled on
         * whatever followed).  A font row needs scale * n, which stays
         * small for any size worth drawing. */
        lcd_window((uint16_t)x, (uint16_t)y,
                   (uint16_t)(x + n - 1), (uint16_t)(y + n - 1));
        for (row = 0; row < 8; row++) {
            uint16_t *dst = band;

            for (sy = 0; sy < scale; sy++) {
                for (col = 0; col < 8; col++) {
                    /* bit 7 is the leftmost pixel of the row */
                    uint16_t v = (g[row] & (0x80u >> col)) ? f : b;

                    for (sx = 0; sx < scale; sx++) {
                        *dst++ = v;
                    }
                }
            }
            lcd_pixels(band, (uint32_t)scale * (uint32_t)n * 2u, row == 0);
        }
        x += n;
    }
    return x;
}

/* Die kantengeglaettete Schrift (font_aa.c).
 *
 * Steht bewusst HIER und nicht in einer eigenen Datei: sie muss denselben
 * Weg auf das Glas nehmen wie lcd_text -- Fenster setzen, dann ZEILENWEISE
 * schieben -- und dieselbe Farbumrechnung px() benutzen.  Der erste Anlauf
 * lag in einer eigenen Datei und rief lcd_begin/lcd_push des DOOM-Ports,
 * der spaltenweise schiebt; auf dem Panel kam vertauschter Brei heraus.
 *
 * Die vier Deckungsbits je Punkt werden gegen den genannten Hintergrund
 * gemischt.  Das geht, weil der Zeichenkasten ohnehin voll ausgemalt wird:
 * es gibt also immer eine bekannte Farbe darunter.  Die sechzehn
 * Mischfarben werden je Zeichenkette einmal vorab gerechnet.
 */
/* Der Grund als Quelle statt als Farbe.
 *
 * Solange hinter der Schrift eine einzige Farbe lag, genuegte eine
 * Mischtabelle je Zeichenkette.  Mit einem Bild dahinter ist der Grund
 * an jeder Stelle ein anderer -- also wird dort Punkt fuer Punkt
 * gemischt.  Das kostet nur dort etwas, wo wirklich ein Bild liegt:
 * ohne Quelle laeuft alles wie vorher ueber die Tabelle. */
static uint16_t (*grund_quelle)(int x, int y);

void lcd_grund_quelle(uint16_t (*fn)(int x, int y))
{
    grund_quelle = fn;
}

static uint16_t aa_misch(uint16_t fg, uint16_t bg, unsigned a)
{
    unsigned fr = (fg >> 11) & 0x1Fu, fg6 = (fg >> 5) & 0x3Fu, fb = fg & 0x1Fu;
    unsigned br = (bg >> 11) & 0x1Fu, bg6 = (bg >> 5) & 0x3Fu, bb = bg & 0x1Fu;
    unsigned r = (br * (15u - a) + fr * a + 7u) / 15u;
    unsigned g = (bg6 * (15u - a) + fg6 * a + 7u) / 15u;
    unsigned b = (bb * (15u - a) + fb * a + 7u) / 15u;

    return (uint16_t)((r << 11) | (g << 5) | b);
}

static void aa_tabelle(uint16_t *tab, uint16_t fg, uint16_t bg)
{
    unsigned i;
    unsigned fr = (fg >> 11) & 0x1Fu, fg6 = (fg >> 5) & 0x3Fu, fb = fg & 0x1Fu;
    unsigned br = (bg >> 11) & 0x1Fu, bg6 = (bg >> 5) & 0x3Fu, bb = bg & 0x1Fu;

    for (i = 0; i < 16u; i++) {
        unsigned r = (br * (15u - i) + fr * i + 7u) / 15u;
        unsigned g = (bg6 * (15u - i) + fg6 * i + 7u) / 15u;
        unsigned b = (bb * (15u - i) + fb * i + 7u) / 15u;

        tab[i] = px((uint16_t)((r << 11) | (g << 5) | b));
    }
}

static const struct aaglyph *aa_finde(const struct aafont *f, unsigned c)
{
    if (c < f->erstes || c >= (unsigned)f->erstes + f->anzahl) {
        return 0;                      /* nicht im Satz: ueberspringen */
    }
    return &f->gl[c - f->erstes];
}

int lcd_text_aa_w(const char *s, const struct aafont *f)
{
    int w = 0;

    for (; *s; s++) {
        const struct aaglyph *g = aa_finde(f, (unsigned char)*s);

        if (g) {
            w += g->vor;
        }
    }
    return w;
}

int lcd_text_aa(int x, int y, const char *s, uint16_t fg, uint16_t bg,
                const struct aafont *f)
{
    uint16_t tab[16];
    uint16_t (*quelle)(int, int) = (bg == COL_GRUND) ? grund_quelle : 0;
    int zelle = f->zelle;

    aa_tabelle(tab, fg, bg);
    for (; *s; s++) {
        const struct aaglyph *g = aa_finde(f, (unsigned char)*s);
        int ky, kx, bpc;

        if (!g || g->vor <= 0) {
            continue;
        }
        if (x < 0 || y < 0 || x + g->vor > LCD_W || y + zelle > LCD_H) {
            x += g->vor;
            continue;
        }
        bpc = (g->ho + 1) / 2;         /* Bytes je Spalte im Punktefeld */
        lcd_window((uint16_t)x, (uint16_t)y,
                   (uint16_t)(x + g->vor - 1), (uint16_t)(y + zelle - 1));
        for (ky = 0; ky < zelle; ky++) {
            uint16_t *dst = band;

            for (kx = 0; kx < g->vor; kx++) {
                int sp = kx - g->links;
                unsigned a = 0;

                if (sp >= 0 && sp < g->br && ky < g->ho) {
                    uint8_t by = f->px[g->off + sp * bpc + (ky >> 1)];

                    a = (ky & 1) ? (by & 0x0Fu) : (unsigned)(by >> 4);
                }
                if (!quelle) {
                    *dst++ = tab[a];
                } else if (a == 0u) {
                    *dst++ = px(quelle(x + kx, y + ky));   /* nur Grund */
                } else if (a >= 15u) {
                    *dst++ = tab[15];                      /* nur Schrift */
                } else {
                    *dst++ = px(aa_misch(fg, quelle(x + kx, y + ky), a));
                }
            }
            lcd_pixels(band, (uint32_t)g->vor * 2u, ky == 0);
        }
        x += g->vor;
    }
    return x;
}


/* Panel power, for the idle timeout.
 *
 * The backlight is the big consumer, but the glass and its driver draw
 * too, so the ST7789's own sleep is used as well: DISPOFF (0x28) blanks
 * the output, SLPIN (0x10) drops its internal supplies.  Coming back out
 * needs the 120 ms the datasheet asks after SLPOUT, which is the same
 * wait the init sequence already makes. */
void lcd_sleep(void)
{
    lcd_cmd(0x28, 0, 0);               /* display off */
    lcd_cmd(0x10, 0, 0);               /* sleep in */
}

void lcd_wake(void)
{
    lcd_cmd(0x11, 0, 0);               /* sleep out */
    delay_loops(2000000);              /* ~120 ms, as after reset */
    lcd_cmd(0x29, 0, 0);               /* display on */
}

/* A full-screen picture in run length form (src/tools/mkpics.py).
 *
 * It lives here rather than in ui.c because px() -- the panel's byte
 * order -- does, and because the band buffer is already the right place
 * to assemble pixels in.  One window for the whole screen: the panel's
 * address counter walks it by itself. */
/* Ein Stueck Hintergrund, aus der Quelle gemalt.
 *
 * Steht ueberall dort, wo sonst mit der Hintergrundfarbe ausgeraeumt
 * wird: ein Bild hinter der Anzeige heisst, dass "leer machen" nicht
 * mehr schwarz heisst, sondern das Bild an dieser Stelle. */
void lcd_grund_rect(int x0, int y0, int x1, int y1)
{
    int y;

    if (x0 < 0) { x0 = 0; }
    if (y0 < 0) { y0 = 0; }
    if (x1 > LCD_W - 1) { x1 = LCD_W - 1; }
    if (y1 > LCD_H - 1) { y1 = LCD_H - 1; }
    if (!grund_quelle || x0 > x1 || y0 > y1) {
        return;
    }
    lcd_window((uint16_t)x0, (uint16_t)y0, (uint16_t)x1, (uint16_t)y1);
    for (y = y0; y <= y1; y++) {
        int x, n = 0;

        for (x = x0; x <= x1; x++) {
            band[n++] = px(grund_quelle(x, y));
        }
        wdt_kick();
        lcd_pixels(band, (uint32_t)n * 2u, y == y0);
    }
}

void lcd_blit_rle(const uint16_t *runs, uint32_t npairs)
{
    uint32_t i, n = 0;
    int first = 1;

    lcd_window(0, 0, LCD_W - 1, LCD_H - 1);
    for (i = 0; i < npairs; i++) {
        uint32_t cnt = runs[2u * i];
        uint16_t c = px(runs[2u * i + 1u]);

        while (cnt--) {
            band[n++] = c;
            if (n == BAND_PIX) {
                lcd_pixels(band, BAND_PIX * 2u, first);
                first = 0;
                n = 0;
            }
        }
    }
    if (n) {
        lcd_pixels(band, n * 2u, first);
    }
}

/* A 160x120 palette bitmap, doubled to fill the panel.
 *
 * Photographs have no runs worth coding, so they are kept small and
 * stretched here instead: each row is built once at full width and sent
 * twice, which is one pass over the data and no buffer bigger than a
 * row. */
void lcd_blit_pal8(const uint8_t *bits, const uint16_t *pal)
{
    int y, x;

    lcd_window(0, 0, LCD_W - 1, LCD_H - 1);
    for (y = 0; y < 120; y++) {
        const uint8_t *src = bits + (uint32_t)y * 160u;
        uint16_t *d = band;

        for (x = 0; x < 160; x++) {
            uint16_t c = px(pal[src[x]]);

            *d++ = c;
            *d++ = c;
        }
        lcd_pixels(band, LCD_W * 2u, y == 0);
        lcd_pixels(band, LCD_W * 2u, 0);
    }
}

void lcd_fill(uint16_t colour)
{
    lcd_rect(0, 0, LCD_W - 1, LCD_H - 1, colour);
}

void lcd_column(int x, int y0, int y1, const uint16_t *px)
{
    lcd_window((uint16_t)x, (uint16_t)y0, (uint16_t)x, (uint16_t)y1);
    lcd_pixels(px, (uint32_t)(y1 - y0 + 1) * 2, 1);
}
