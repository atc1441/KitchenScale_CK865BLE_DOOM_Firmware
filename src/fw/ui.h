/* Main menu state and drawing. */
#ifndef UI_H
#define UI_H
#include <stdint.h>

/* Screens.  The weight is on the main one the whole time, so there is no
 * "weigh" entry: the list only holds the things a press can do. */
enum { UI_MAIN = 0, UI_SETTINGS, UI_HISTORY, UI_INFO, UI_PICS, UI_GRUND };

#define UI_ITEM_TARE  0
#define UI_ITEM_DOOM  1
#define UI_ITEM_PICS  2
#define UI_ITEM_SET   3
#define UI_ITEM_HIST  4
#define UI_ITEM_INFO  5
#define UI_ITEM_OFF   6
#define UI_ITEM_COUNT 7

/* Die Reihenfolge ist nach Thema sortiert, nicht nach Alter: erst
 * alles, was man sieht (Licht, Dimmen, Standby, Farbe), dann der Ton,
 * dann das Spiel, dann der eine Eintrag, der etwas wegwirft, und zum
 * Schluss der Weg hinaus. */
#define UI_SET_LANG     0
#define UI_SET_HELL     1
#define UI_SET_DIMMEN   2
#define UI_SET_STANDBY  3
#define UI_SET_FARBE    4
#define UI_SET_GRUND    5
#define UI_SET_SOUND    6
#define UI_SET_MELODIE  7
#define UI_SET_ABSCHALT 8
#define UI_SET_DOOM     9
#define UI_SET_DOOMTON  10
#define UI_SET_CLEAR    11
#define UI_SET_BACK     12
#define UI_SET_COUNT    13

struct ui_state {
    int32_t  grams;        /* current reading */
    uint32_t battery_mv;   /* battery voltage in millivolts */
    int      stable;       /* reading has settled */
    int      selected;     /* highlighted entry of the current screen */
    int      screen;       /* UI_MAIN, UI_SETTINGS, UI_HISTORY, UI_INFO */
    int      confirm;      /* an entry asked "sure?" and waits for a second press */
    /* Ladezustand aus board.c: 0 nichts, 1 laedt, 2 voll.  Steht als
     * Marke in der Akkuzeile. */
    int      charge;
    /* Sekunden, bis die Waage von selbst in den Standby geht; -1 heisst
     * "nie" (die Zeit steht auf aus).  Die Anzeige zeigt das im
     * Hauptbild, damit man nicht raten muss, wann sie dunkel wird. */
    int32_t  standby_s;
    /* For the status screen.  Filled by the platform, because the sizes
     * come from its linker symbols and the clock from its tick; this file
     * only formats them. */
    uint32_t uptime_s;
    uint32_t stack_used;   /* bytes of stack ever touched */
    uint32_t flash_used;   /* bytes of the image */
    uint32_t flash_free;   /* bytes left before the settings page */
    uint32_t ram_core;     /* .data + .bss */
    uint32_t ram_free;     /* bytes above the fixed core */
};

void ui_splash(void);
void ui_aus_bild(void);
void ui_doom_lade(void);
/* One of the generated pictures, full screen. */
void ui_pic(int idx);
void ui_draw(const struct ui_state *s);
void ui_invalidate(void);
/* Text in the language the store is set to. */
const char *ui_text(int id);
/* Einen Eintrag der Einstellungen eine Stufe weiterschalten.
 *
 * Die Reihenfolge der Werte steht in ui.c, bei der Anzeige -- und nur
 * dort.  Wer stellt, geht durch dieselbe Leiter wie der, der zeichnet. */
void ui_setting_weiter(int which);

/* Die sichtbaren Eintraege.
 *
 * Steht DOOM auf aus, verschwindet es aus dem Hauptbild und seine
 * eigene Einstellung mit ihm -- nicht ausgegraut, sondern weg.  Die
 * Listen sind darum nicht mehr fest: die Auswahl zaehlt sichtbare
 * Plaetze, und wer auf einen Tastendruck reagiert, fragt hier nach dem
 * Eintrag, der an diesem Platz steht. */
/* 1, wenn der Eintrag gerade ausgegraut ist und nichts tun darf. */
int ui_main_tot(int id);
int ui_main_count(void);
int ui_main_id(int platz);
int ui_main_platz(int id);
int ui_set_count(void);
int ui_set_id(int platz);
int ui_set_platz(int id);

/* Text ids.  Kept small and explicit rather than clever: the table in
 * ui.c has one row per language and the compiler checks the count. */
enum {
    T_TITLE = 0, T_WEIGHT, T_BATTERY,
    /* T_OFF heisst in der Anzeige STANDBY, nicht AUS: die Waage
     * schaltet nicht wirklich ab, sie schlaeft bei 45 uA und ein
     * Tastendruck holt sie in 0,3 s zurueck.  "AUS" waere
     * irrefuehrend.  T_STANDBY heisst dafuer jetzt ANZEIGE -- das
     * ist die Zeit, nach der die Anzeige dunkel wird, und zwei
     * Eintraege namens STANDBY waeren nicht zu unterscheiden. */
    T_TARE, T_DOOM, T_SETTINGS, T_HISTORY, T_OFF,
    T_LANG, T_STANDBY, T_SOUND, T_DETAIL, T_BACK,
    T_ON, T_OFF_VAL, T_NEVER, T_MIN, T_EMPTY,
    T_FINE, T_COARSE, T_QUIET, T_MEDIUM, T_LOUD,
    T_STATUS, T_BUILT, T_TIME, T_FLASH, T_RAM, T_STACK, T_UPTIME,
    T_PICS, T_CLEAR, T_SURE,
    T_MELODIE, T_ABSCHALT, T_AUS_HINWEIS, T_FARBE,
    T_F0, T_F1, T_F2, T_F3, T_F4, T_F5,
    T_LOADING, T_DOOM_HINT, T_DUR,
    T_LADEN, T_VOLL, T_LICHT, T_DIMMEN, T_DOOMTON,
    T_GRUND, T_G1, T_G2, T_G3,
    T_NICHT_LADEN,
    T_COUNT
};

#endif
