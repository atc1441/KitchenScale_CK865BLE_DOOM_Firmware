/* The scale's own panel driver (src/fw/lcd.c) and the DOOM port both call
 * their entry points lcd_*.  The driver is compiled into this image with
 * this header forced in front of it, so it appears under panel_* names and
 * the port keeps the lcd_* ones for its own API (plat/lcd_hs6621.c). */
#ifndef FW_RENAME_H
#define FW_RENAME_H

#define lcd_init        panel_init
#define lcd_window      panel_window
#define lcd_cmd         panel_cmd
#define lcd_pixels      panel_pixels
#define lcd_fill        panel_fill
#define lcd_rect        panel_rect
#define lcd_column      panel_column
#define lcd_set_madctl  panel_set_madctl
#define lcd_set_order   panel_set_order
#define lcd_sleep       panel_sleep
#define lcd_wake        panel_wake
#define lcd_colmajor    panel_colmajor
#define lcd_madctl      panel_madctl
#define lcd_text        panel_text
#define LCD_W           PANEL_W
#define LCD_H           PANEL_H

#endif
