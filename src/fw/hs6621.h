/* hs6621.h -- minimal BSP for the OnMicro HS6621CG as found on the CK865BLE
 * kitchen-scale board.
 *
 * OnMicro publishes no SDK for this part, so the mask ROM at 0x00100000 is
 * used as one: it carries a complete serial-bus (SFB) driver that the stock
 * firmware itself calls.  Every address below was recovered from the dumps in
 * dumps/ and verified on the device (see notes/02 and notes/04).
 */
#ifndef HS6621_H
#define HS6621_H

#include <stdint.h>
#include <stddef.h>

/* ---- memory map ------------------------------------------------------ */
#define MASK_ROM_BASE   0x00100000u   /* 64 KB, mirrored 16x up to 0x1FFFFF */
#define INT_FLASH_XIP   0x00400000u   /* internal 1 MB serial flash, cached  */
#define EXT_FLASH_XIP   0x00800000u   /* external 8 MB, only 4 MB mapped     */
#define SRAM_BASE       0x20000000u
#define SYS_BASE        0x40000000u
#define SYS_CHIP_INFO   (SYS_BASE + 0x04)   /* 0xC0B16621 -> chip id 0x6621 */
#define PINMUX_BASE     (SYS_BASE + 0x80)   /* 7 bits per pin, 4 pins/word  */

#define SFB_INT_FLASH   0x51000000u   /* internal flash, 2-line (dual)      */
#define SFB_EXT_FLASH   0x53000000u   /* external flash, 4-line (quad)      */
#define SFB_LCD         0x55000000u   /* ST7789 panel                        */

#define IMAGE_BASE      0x00403000u   /* where the boot ROM expects the app  */
#define IMAGE_MAGIC     0x46533252u   /* "R2SF"                              */
#define IMAGE_CHIPID    0x6621CB10u   /* chip id 0x6621 + version 0xCB10     */

/* ---- the request descriptor every SFB call takes --------------------- */
typedef struct {
    uint32_t cmd_addr;   /* +0x00 command in [31:24], address in [23:0] */
    uint32_t rsvd;       /* +0x04 */
    uint8_t  cmd_bits;   /* +0x08 bits of command+address+dummy: 8, 0x20, 0x28 */
    uint8_t  pad[3];
    void    *buf;        /* +0x0C */
    uint32_t len;        /* +0x10 */
} sfb_req_t;

/* ---- mask-ROM entry points (thumb) ----------------------------------- */
#define ROM_FN(ret, name, args, addr) \
    static ret (*const name) args = (ret (*) args)((addr) | 1u)

ROM_FN(void,     rom_pinmux,       (uint32_t pin, uint32_t func),      0x00108920);
/* GPIO, by bit mask over the 32 pins. */
ROM_FN(void,     rom_gpio_mode,    (uint32_t mask, uint32_t mode),     0x00105CE8);
ROM_FN(void,     rom_gpio_write,   (uint32_t mask, uint32_t value),    0x0010AE18);
ROM_FN(void,     rom_gpio_dir,     (uint32_t mask, int dir),           0x0010ADF0);
ROM_FN(void,     rom_gpio_pull,    (uint32_t mask, uint32_t pull),     0x00105C94);
ROM_FN(void,     rom_gpio_drive,   (uint32_t mask, uint32_t v),        0x0010AD40);
/* App routine, left intact in flash: completes the pad setup. */
ROM_FN(void,     app_pad_setup,    (uint32_t mask, uint32_t v),        0x00438CE8);

/* GPIO registers, read out of the ROM primitives at 0x0010ADF0/0x0010AE18.
 * The ROM calls turned out to be inert this early in a standalone boot --
 * measured with trace_gpio.py and a stock/custom register diff -- so the
 * board code drives these directly. */
#define GPIO_IN      0x41200000u   /* input level            */
#define GPIO_OUT     0x41200004u   /* output level           */
#define GPIO_DIR_SET 0x41200010u   /* write mask: make output */
#define GPIO_DIR_CLR 0x41200014u   /* write mask: make input  */
/* Per-pin write window.  The ROM's gpio_write (0x0010AE18) indexes it by
 * the *mask byte*, not the pin number: one 0x400 block per group of eight
 * pins, and inside it the offset is the bit mask times four. */
#define GPIO_BIT(p)  (0x41201000u + ((uint32_t)(p) / 8u) * 0x400u                       + (1u << ((uint32_t)(p) % 8u)) * 4u)

/* Use the ROM primitives: they know the mask-indexed write window and the
 * stock drives every pin through them.  (They look inert in a build that
 * boots standalone, but that is the missing clock of notes/07 section 14,
 * not the calls.) */
static inline void gpio_out(unsigned pin, unsigned level)
{
    rom_gpio_dir(1u << pin, -1);
    rom_gpio_write(1u << pin, level ? 0xFFFFFFFFu : 0u);
}

static inline void gpio_in(unsigned pin)
{
    rom_gpio_dir(1u << pin, 0);
}
/* Switch the system clock over to the crystal and wait for it to be ready.
 *   0x400E0050 &= ~0x20 ; 0x400E0008 |= 0x10000 ; delay ;
 *   0x400E0024 |= 0x1000000 ; poll 0x40001070 bit 0
 * A standalone build runs on the internal oscillator until this is called.
 * That is what kept the panel dark: 0x4000100C bit 5 and 0x40001070 bits
 * 15/16 are clock-ready status, not enables -- they refuse to be written --
 * and without the crystal the GPIO and pad blocks do not latch writes at
 * all, so every panel routine we ported was writing into the void. */
ROM_FN(void,     rom_clock_xtal,   (void),                             0x00105110);
ROM_FN(void,     rom_delay_ms,     (uint32_t ms),                      0x0010627E);
/* DMA path: fast, but completion is signalled from an interrupt, so it only
 * works while the stock firmware's ISRs are still in place. */
ROM_FN(void,     rom_sfb_write_dma,(uint32_t c, int l, int m, sfb_req_t *r), 0x0010A1E0);
/* Polled path: no interrupts needed -- what a standalone firmware wants. */
ROM_FN(void,     rom_sfb_write,    (uint32_t c, int l, sfb_req_t *r, int m), 0x0010A554);
ROM_FN(void,     rom_sfb_read,     (uint32_t c, int l, sfb_req_t *r, int n), 0x0010A2E0);
ROM_FN(uint32_t, rom_flash_jedec,  (uint32_t c, int l),                0x001091D0);
ROM_FN(uint32_t, rom_flash_sr1,    (uint32_t c, int l),                0x00108DA4);
ROM_FN(uint32_t, rom_flash_sr2,    (uint32_t c, int l),                0x00108DD2);
ROM_FN(void,     rom_flash_read03, (uint32_t c, int l, uint32_t a, void *b, uint32_t n), 0x0010982C);
ROM_FN(void,     rom_flash_dual,   (uint32_t c, int l, uint32_t a, void *b, uint32_t n), 0x00109904);
ROM_FN(void,     rom_flash_quad,   (uint32_t c, int l, uint32_t a, void *b, uint32_t n), 0x00109998);
ROM_FN(void,     rom_flash_erase4k,(uint32_t c, int l, uint32_t a),    0x001092F0);
ROM_FN(void,     rom_flash_erase64k,(uint32_t c, int l, uint32_t a),   0x00109352);
ROM_FN(void,     rom_flash_program,(uint32_t c, int l, uint32_t a, const void *b, uint32_t n), 0x001094BC);
ROM_FN(void,     rom_flash_write,  (uint32_t c, int l, uint32_t a, const void *b, uint32_t n), 0x0010955C);
ROM_FN(void,     rom_sfb_config,   (uint32_t c, int l, const void *cfg), 0x0010A754);
ROM_FN(void,     rom_sfb_lcd_config,(uint32_t c, int l, const void *cfg), 0x0010A820);
ROM_FN(void,     rom_sfb_reset,    (uint32_t c),                        0x0010A648);
ROM_FN(void,     rom_sfb_enable,   (uint32_t c, int l),                 0x0010A9A8);
/* The line parameters only take effect once this commits them. */
ROM_FN(void,     rom_sfb_commit,   (uint32_t c, int l, uint32_t v),     0x0010A964);
ROM_FN(uint32_t, rom_sfb_save,     (uint32_t c, int l),                 0x0010A95C);
ROM_FN(uint32_t, rom_sfb_busy,     (uint32_t c),                        0x0010A734);
ROM_FN(void,     rom_sfb_release,  (uint32_t c, uint32_t v),            0x0010A6C0);
/* Command transfer (what the stock lcd_cmd uses). */
ROM_FN(void,     rom_sfb_cmd,      (uint32_t c, int l, sfb_req_t *r),   0x0010A104);

/* Controller configuration, same layout the stock firmware uses:
 *   +0x00 clock in Hz, +0x04 line mode, +0x05 dummy-cycle delay */
typedef struct {
    uint32_t clock_hz;
    uint8_t  line;
    uint8_t  delay;
    uint8_t  pad[2];
    uint32_t rsvd[2];
} sfb_cfg_t;

/* Watchdog. The down-counter sits in bits 31:16 of 0x400E0094 and ticks at
 * 128 Hz; bit 0 of the same word is a busy flag. Feeding it means writing the
 * magic pair 0x5555, 0xAAAA to 0x400E00E8, each write only once the busy flag
 * is clear -- exactly what the mask ROM does at 0x0010B1D0. Without it the
 * chip resets after about 16 s and takes the debug link with it. */
#define WDT_COUNTER 0x400E0094u
#define WDT_KEY     0x400E00E8u

#define REG32(a) (*(volatile uint32_t *)(uintptr_t)(a))


#define REG8(a)  (*(volatile uint8_t  *)(uintptr_t)(a))

/* ---- panel ----------------------------------------------------------- */
#define LCD_W 320
#define LCD_H 240

void lcd_init(void);
void lcd_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1);
void lcd_cmd(uint8_t cmd, const void *data, uint32_t len);
/* first = 1 starts a new RAMWR (0x2C), 0 continues it (0x3C): a fresh RAMWR
 * would rewind the address pointer to the window origin. */
void lcd_pixels(const void *px, uint32_t bytes, int first);
void lcd_fill(uint16_t colour);
void lcd_blit_rle(const uint16_t *runs, uint32_t npairs);
void lcd_blit_pal8(const uint8_t *bits, const uint16_t *pal);
void lcd_rect(int x0, int y0, int x1, int y1, uint16_t colour);
/* One DOOM column: window x..x, y0..y1, pixels top to bottom. */
void lcd_column(int x, int y0, int y1, const uint16_t *px);
void lcd_set_madctl(uint8_t v);
/* Column-major addressing for the game, see lcd.c. */
void lcd_set_order(int on);
void lcd_sleep(void);
void lcd_wake(void);
int  lcd_colmajor(void);
/* 8x8 font, ASCII 32..126, integer scaling. Returns the x after the text. */
int lcd_text(int x, int y, const char *s, uint16_t fg, uint16_t bg, int scale);
uint8_t lcd_madctl(void);

static inline uint16_t rgb(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

void delay_loops(uint32_t n);        /* kicks the watchdog as it goes */

static inline void wdt_key(uint32_t k)
{
    uint32_t guard = 10000u;
    while ((REG32(WDT_COUNTER) & 1u) && --guard) {
    }
    REG32(WDT_KEY) = k;
}

static inline void wdt_kick(void)
{
    wdt_key(0x5555u);
    wdt_key(0xAAAAu);
}

static inline uint32_t wdt_counter(void) { return REG32(WDT_COUNTER) >> 16; }

/* board.c -- pin multiplexer and external-flash controller */
void board_clocks(void);
void board_panel_reset(void);
void board_panel_gpio(void);
void board_panel_power(void);
void board_buttons(void);
void board_wake_on(uint32_t pins);
void board_power_off(uint32_t wake_pins);
void board_tone_init(void);
void board_tone(uint32_t period, uint32_t duty);
void board_pads(void);
extern uint32_t g_clock_wait, g_clock_ready;
void board_pinmux(void);
void board_ext_flash_init(void);
uint32_t board_pinmux_word(unsigned pin);
/* Der Hintergrund kommt nicht aus einer Farbe, sondern aus einer Quelle.
 *
 * Wer diesen Wert als Hintergrundfarbe uebergibt, sagt damit: hol dir
 * den Grund fuer jeden Punkt einzeln bei der gesetzten Quelle.  Es ist
 * ein fast schwarzer Wert und keine 0, damit ein vergessenes COL_BG
 * nicht versehentlich dasselbe bedeutet. */
#define COL_GRUND 0x0001u
void lcd_grund_quelle(uint16_t (*fn)(int x, int y));
void lcd_grund_rect(int x0, int y0, int x1, int y1);

/* Bildabzug ueber den Binaerkanal des RTT (lcd.c). */
void lcd_schnappschuss(int an);
int  lcd_schnappschuss_an(void);

void board_backlight(unsigned percent);
void board_backlight_level(unsigned percent);
/* Ladeerkennung: 0 nichts, 1 laedt, 2 voll.  board_charge_tick will
 * einmal je Millisekunde das GPIO-Eingangswort sehen. */
extern volatile uint8_t board_charge;
void board_charge_tick(uint32_t in);
/* Eine echte Wandlung des Akkukanals; 0 heisst: keine Antwort. */
uint32_t board_battery_raw(void);
void board_adc_init(void);

#endif /* HS6621_H */
