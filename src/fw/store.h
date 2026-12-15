/* Settings and weighing history, kept in internal flash. */
#ifndef STORE_H
#define STORE_H
#include <stdint.h>

#define STORE_HISTORY 12               /* weighings kept */

enum { LANG_DE = 0, LANG_EN = 1, LANG_COUNT = 2 };

/* Farbschemen der Oberflaeche (ui.c). */
#define FARBEN 6

/* Minuten bis zum Standby; 0 heisst nie.  Dunkel wird es
 * FRONT_DUNKEL_MS vorher (front.c). */
enum { STANDBY_OFF = 0, STANDBY_MAX = 5 };   /* 0 = nie, sonst Minuten */

/* Helligkeit des Hintergrundlichts, in Prozent.
 *
 * Das Licht ist der einzige Verbraucher dieser Waage, auf den es
 * ankommt: von den 89 mA im hellen Betrieb sind 11,6 mA alles uebrige
 * zusammen.  Gespeichert wird der Prozentwert selbst, nicht ein Index --
 * so bleibt die Null frei und heisst "noch nie eingestellt".  Eine
 * Einstellungsseite aus der Zeit vor dieser Einstellung kommt dadurch
 * mit vollem Licht hoch statt stockdunkel, ohne dass die Seite
 * verworfen und der Verlauf mit ihr weggeworfen werden muesste. */
#define HELL_STUFEN 5
#define HELL_STD    100u
extern const uint8_t hell_stufen[HELL_STUFEN];

/* Sekunden ohne alles, bis das Licht von selbst zurueckgeht.
 *
 * Das Dimmen im Hauptbild ist die Stufe vor dem Dunkelwerden: wer
 * wiegt, schaut die ersten Sekunden hin und danach nicht mehr, und
 * solange noch etwas auf der Platte liegt, soll die Waage nicht gleich
 * ganz ausgehen.  DIM_NIE schaltet es ab, die 0 heisst wieder "nie
 * eingestellt" und wirkt wie DIM_STD -- dasselbe Spiel wie bei der
 * Helligkeit, und aus demselben Grund: das Byte war Fuellung. */
/* Hintergrundbilder des Hauptbildes.
 *
 * Nur die drei Fotos stehen zur Wahl: sie liegen als Palettenbild vor
 * (160x120 Indizes, beim Zeichnen verdoppelt), und damit ist der Punkt
 * an einer Stelle ein Nachschlagen.  Das vierte Bild ist als
 * Lauflaengen gespeichert -- es nachzuschlagen hiesse, die Zeile jedes
 * Mal von vorn abzurollen. */
#define GRUND_STUFEN 4                 /* aus, und drei Bilder */

#define DIM_STUFEN  5
#define DIM_NIE     255u
#define DIM_STD     20u
extern const uint8_t dim_stufen[DIM_STUFEN];

/* One weighing.
 *
 * The settled value alone said little afterwards, so each entry carries
 * what the scale saw while the thing was on the pan: the extremes, how
 * long it lay there, and when -- in uptime, because this device has no
 * clock of its own. */
struct hist_entry {
    int32_t  grams;                    /* the value that was recorded */
    int32_t  peak;                     /* highest reading while on */
    int32_t  low;                      /* lowest reading while on */
    uint16_t at_s;                     /* uptime in seconds when taken off */
    uint16_t dur_s;                    /* seconds it stayed on the pan */
};

struct store {
    uint8_t  lang;                     /* LANG_* */
    uint8_t  standby_min;              /* 0 = nie, sonst 1..STANDBY_MAX */
    uint8_t  sound;                    /* 0 off, 1 on */
    uint8_t  n_hist;                   /* entries in use, 0..STORE_HISTORY */
    uint8_t  next_hist;                /* where the next one goes */
    /* Set while DOOM is running, so the scale can tell a return from the
     * game from a cold start.  It cannot be kept in RAM: everything the
     * image owns is cleared within the first millisecond of the boot
     * (measured), and the boot ROM scribbles over the rest. */
    uint8_t  in_game;
    uint8_t  detail;                   /* frueher FEIN/GROB; wird nicht
                                        * mehr gelesen, das Spiel laeuft
                                        * nur noch grob */
    uint8_t  mel_start;                /* 0 aus, 1 an: Melodie beim Start */
    uint8_t  mel_aus;                  /* 0 aus, 1 an: Abschaltbild und -ton */
    uint8_t  farbe;                    /* Farbschema, 0..FARBEN-1 */
    uint8_t  hell;                     /* Licht in Prozent, 0 = ungesetzt */
    uint8_t  dim_s;                    /* Dimmen nach x s, 0 = ungesetzt */
    uint8_t  doom_ton;                 /* 0 aus, 1 an: der Ton im Spiel */
    /* Platz fuer die naechsten drei Einstellungen.
     *
     * Bis hierher ging jede neue Einstellung in eine Fuellbyte-Luecke,
     * die der Ausrichtung von hist[] wegen ohnehin dastand -- das
     * Seitenlayout blieb, und mit ihm der Verlauf.  Mit doom_ton war
     * die Luecke voll, und dieser Kopf ist um vier Bytes gewachsen.
     * Drei davon stehen leer herum, damit das nicht gleich wieder
     * passiert: wer die naechste Einstellung dazunimmt, nimmt eine von
     * hier und muss nichts umziehen. */
    /* Herum gedreht, und das mit Absicht: 0 heisst "DOOM ist da".
     *
     * Das Byte war eines der drei freien, und frei heisst null -- in
     * jeder Seite, die vor dieser Einstellung geschrieben wurde.  Waere
     * 1 das Vorhandensein, kaeme jede solche Seite ohne DOOM hoch.  So
     * herum ist die Null der Normalfall, und niemand verliert das Spiel
     * durch ein Firmware-Update. */
    uint8_t  doom_aus;                 /* 1 = DOOM aus dem Menue nehmen */
    uint8_t  grund;                    /* 0 = schwarz, sonst Bild 1..3 */
    uint8_t  frei[1];
    struct hist_entry hist[STORE_HISTORY];   /* newest at next_hist - 1 */
};

/* Reads the page, or fills in the defaults if it has never been written. */
void store_load(void);
/* Writes the page back.  Takes about a tenth of a second and runs with
 * interrupts off, so call it when something really changed. */
int  store_save(void);
struct store *store(void);
void store_add_weight(const struct hist_entry *e);
/* Das Hintergrundlicht: gueltige Prozent (auch fuer eine nie gesetzte
 * oder unsinnige Einstellung) und einen Schritt weiter, zyklisch. */
unsigned store_hell(void);
/* Sekunden bis zum Dimmen, oder DIM_NIE. */
unsigned store_dim(void);

#endif
