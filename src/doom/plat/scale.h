/* What the DOOM platform backend needs from the scale's own firmware.
 *
 * Declared here rather than by including src/fw/hs6621.h, because that
 * header names the panel driver lcd_* and the port uses those names for its
 * own display API.  The driver is compiled into this image under panel_*
 * (plat/fw_rename.h); these are the matching declarations.
 */
#ifndef PLAT_SCALE_H
#define PLAT_SCALE_H

#include <stdint.h>

#define REG32(a) (*(volatile uint32_t *)(uintptr_t)(a))

#define GPIO_IN        0x41200000u
#define SFB_EXT_FLASH  0x53000000u

#define PANEL_W 320
#define PANEL_H 240

/* Watchdog: counter at 0x400E0094 bit 0 is busy, key register 0x400E00E8. */
static inline void wdt_key(uint32_t k)
{
    uint32_t guard = 10000u;

    while ((REG32(0x400E0094u) & 1u) && --guard) {
    }
    REG32(0x400E00E8u) = k;
}

/* Feeding is rate limited.  The menu firmware fed the watchdog once per
 * main-loop pass and was fine; this image feeds it from a 1 kHz tick and
 * from every pass of a fill loop, and that brought the chip down in a reset
 * loop within seconds.  The gate below lets at most one feed through per
 * tick window (plat_hs6621.c opens it), which keeps the rate near 10 Hz
 * against a timeout of about 32 s.
 *
 * The two key words must arrive as a pair.  This image feeds the watchdog
 * from the millisecond tick as well as from long-running code, and an
 * interrupt landing between them splits the sequence -- which the hardware
 * answers with a reset.  So the pair runs with interrupts masked. */
extern volatile uint32_t g_wdt_gate;

static inline void wdt_kick(void)
{
    uint32_t primask;

    if (!g_wdt_gate) {
        return;
    }
    __asm__ volatile("mrs %0, primask\n cpsid i" : "=r"(primask));
    g_wdt_gate = 0;
    wdt_key(0x5555u);
    wdt_key(0xAAAAu);
    __asm__ volatile("msr primask, %0" : : "r"(primask));
}

/* Mask-ROM flash driver.  These are fixed addresses in the chip's ROM, not
 * link-time symbols, so they are called through constant pointers.  The
 * external chip is quad-capable, which is what its controller is set up
 * for; the quad read is the fast one. */
#define ROM_FN(ret, name, args, addr)     static ret (*const name) args = (ret (*) args)((addr) | 1u)

ROM_FN(uint32_t, rom_flash_jedec, (uint32_t c, int l), 0x001091D0);
/* The ROM's power manager: 1 is a plain wfi, 3 reaches the power-down
 * that does not return (see board.c). */
ROM_FN(void, rom_sleep, (uint32_t mode), 0x001063A8);
ROM_FN(void, rom_flash_quad,
       (uint32_t c, int l, uint32_t a, void *b, uint32_t n), 0x00109998);
/* The plain 0x03 read: one data line instead of four, but a different
 * setup cost -- which is what decides small reads (see nor_init). */
ROM_FN(void, rom_flash_read03,
       (uint32_t c, int l, uint32_t a, void *b, uint32_t n), 0x0010982C);

static inline void rom_flash_read(uint32_t ctrl, uint32_t addr,
                                  uint8_t *buf, uint32_t len)
{
    rom_flash_quad(ctrl, 0, addr, buf, len);
}

/* Busy wait that keeps the watchdog fed (src/fw/startup.c has the same one,
 * but this image brings its own startup). */
void delay_loops(uint32_t n);

/* src/fw/board.c */
void board_pads(void);
void board_pinmux(void);
void board_clocks(void);
void board_panel_power(void);
void board_buttons(void);
void board_wake_on(uint32_t pins);
void board_power_off(uint32_t wake_pins);
void board_tone_init(void);
void board_tone(uint32_t period, uint32_t duty);
void board_panel_reset(void);
void board_ext_flash_init(void);
/* Bildabzug: der Treiber der Waage schreibt jeden Punkt mit, der auf
 * das Panel geht (src/fw/lcd.c).  plat_schnapp_wunsch setzt die Taste
 * 'p' im RTT-Rueckkanal; wer das Bild zeichnet, loescht ihn wieder. */
void lcd_schnappschuss(int an);
int  lcd_schnappschuss_an(void);
extern volatile uint8_t plat_schnapp_wunsch;

void board_backlight(unsigned percent);
void board_backlight_level(unsigned percent);
/* Ladeerkennung: 0 nichts, 1 laedt, 2 voll.  Gespeist aus dem
 * Tastenscan, der das GPIO-Wort ohnehin schon liest. */
extern volatile uint8_t board_charge;
void board_charge_tick(uint32_t in);
/* Eine echte Wandlung des Akkukanals; 0 heisst: keine Antwort. */
uint32_t board_battery_raw(void);
void board_adc_init(void);

/* src/fw/lcd.c, under its renamed entry points */
void panel_init(void);
void panel_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1);
void panel_pixels(const void *px, uint32_t bytes, int first);
void panel_column(int x, int y0, int y1, const uint16_t *px);
void panel_rect(int x0, int y0, int x1, int y1, uint16_t colour);
void panel_set_madctl(uint8_t v);
void panel_set_order(int on);
void panel_sleep(void);
void panel_wake(void);
int  panel_colmajor(void);
uint8_t panel_madctl(void);
int  panel_text(int x, int y, const char *s, uint16_t fg, uint16_t bg, int scale);

/* src/fw/rtt.c */
void rtt_init(void);
void rtt_puts(const char *s);
int  rtt_getc(void);

#endif
