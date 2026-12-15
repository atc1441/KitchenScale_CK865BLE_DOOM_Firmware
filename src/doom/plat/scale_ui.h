/* The scale front end, as the DOOM image sees it: our menu and load-cell
 * code from src/fw, with the display calls that clash with the port's
 * renamed away (plat/fw_rename.h). */
#ifndef PLAT_SCALE_UI_H
#define PLAT_SCALE_UI_H

#include <stdint.h>

#include "lcd.h"            /* the port's lcd_fill/lcd_text */
#include "../../fw/ui.h"    /* struct ui_state, UI_ITEM_*  (not the port's ui.h) */
#include "../../fw/scale.h" /* CS1237 readout (not plat/scale.h) */

void front_menu(void);

#endif
