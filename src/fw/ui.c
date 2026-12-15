/* Main menu for the CK865BLE scale.
 *
 * The scale stays a scale: weight and battery are on screen, and DOOM is one
 * entry in the list rather than something that replaces normal use.
 */
#include "hs6621.h"
#include "store.h"
#include "ui.h"
#include "font_aa.h"
#include "pics.h"

/* Farben.
 *
 * Schwarzer Grund, ein Akzent und drei Grautoene -- mehr braucht es
 * nicht.  Die grosse Zahl steht weiss, weil das auf Schwarz am besten
 * lesbar ist; solange die Waage noch zappelt, ist sie grau.  Das ist die
 * Vertrauensanzeige: die Farbe sagt, ob der Wert steht.
 *
 * Der Akzent ist waehlbar (Einstellung FARBE).  Der Standby-Eintrag
 * bekommt in jedem Schema eine ANDERE Farbe als der Akzent -- er ist der
 * einzige, der etwas Endgueltiges tut, und das soll man sehen, auch wenn
 * der Akzent selbst schon warm ist. */
#define COL_BG      0x0000             /* schwarz */
#define COL_TITLE   0xFFFF
#define COL_VALUE   0xFFFF             /* weiss: der stehende Wert */
#define COL_UNRUHE  0x8C71             /* grau: der Wert zappelt noch */
#define COL_SEL_FG  0x0000             /* schwarz auf dem Akzentbalken */
#define COL_RULE    0x18E3

struct schema {
    uint16_t akzent;                   /* Auswahlbalken, Einheit, Werte */
    uint16_t item;                     /* Listeneintraege */
    uint16_t label;                    /* Beschriftungen */
    uint16_t standby;                  /* der Standby-Eintrag */
};

/* Das Grau der Beschriftungen war zu dunkel.
 *
 * 0x632C sind (99, 101, 99) -- auf Schwarz gerade noch zu ahnen, und
 * auf einem Foto dahinter gar nicht mehr.  0x8C51 sind (140, 137, 140):
 * deutlich lesbar, und immer noch klar hinter den Listeneintraegen
 * (0xBDF7, also (189, 190, 189)) zurueck.  Die Rangfolge bleibt, nur
 * der Abstand nach unten wird kleiner. */
static const struct schema schemata[FARBEN] = {
    /* Tuerkis   */ { 0x06BF, 0xBDF7, 0x8C51, 0xFD20 },
    /* Bernstein */ { 0xFD20, 0xBDF7, 0x8C51, 0x06BF },
    /* Gruen     */ { 0x2FEA, 0xBDF7, 0x8C51, 0xFD20 },
    /* Magenta   */ { 0xF81F, 0xBDF7, 0x8C51, 0x07FF },
    /* Rot       */ { 0xF9A6, 0xBDF7, 0x8C51, 0x07FF },
    /* Weiss     */ { 0xFFFF, 0x9CD3, 0x7BEF, 0xFD20 },
};

/* Zwei Farben halbe-halbe.
 *
 * Gebraucht fuer die blassen Nachbarwerte auf dem Auswahlbalken: grau
 * auf Tuerkis ist schmutzig, aber die Schrift zur Haelfte in den Grund
 * gemischt sieht genau so aus, wie sie soll -- zurueckgenommen, in der
 * Farbe des Balkens, in jedem Schema. */
static uint16_t misch(uint16_t a, uint16_t b)
{
    return (uint16_t)(((((a >> 11) & 0x1Fu) + ((b >> 11) & 0x1Fu)) / 2u) << 11)
         | (uint16_t)(((((a >> 5) & 0x3Fu) + ((b >> 5) & 0x3Fu)) / 2u) << 5)
         | (uint16_t)((((a & 0x1Fu) + (b & 0x1Fu)) / 2u));
}

/* Das Hintergrundbild des Hauptbildes.
 *
 * Die drei Fotos liegen als Palettenbild vor -- 160x120 Indizes, beim
 * Zeichnen verdoppelt (pics.h).  Der Punkt an einer Stelle ist damit
 * zweimal Schieben und zweimal Nachschlagen, und genau deshalb stehen
 * nur diese drei zur Wahl: das vierte Bild ist als Lauflaengen
 * gespeichert, und dort einen einzelnen Punkt zu holen hiesse, die
 * Zeile jedes Mal von vorn abzurollen.
 *
 * Jeder Kanal wird auf drei Achtel gedrueckt.  Ein Foto in voller
 * Helligkeit mit Schrift darueber ist ein Plakat und kein Anzeigebild
 * -- und die Haelfte reichte noch nicht: ueber dem hellen Himmel der
 * Bruecke war die graue Beschriftung kaum zu lesen.  Drei Achtel sind
 * ein Viertel plus ein Achtel, beides einzeln maskiert, damit kein
 * Kanal in den naechsten laeuft; die Summe bleibt in jedem Kanal unter
 * seinem Hoechstwert, also kann auch die Addition nicht ueberlaufen.
 *
 * Die Masken muessen zum Schiebeweg passen, und zwar je Kanal: nach
 * c >> 3 liegen Rots zwei verbliebene Bits auf 12 und 11, Gruens drei
 * auf 7 bis 5 und Blaus zwei auf 1 und 0 -- das ist 0x18E3.  Eine
 * Maske, die dabei Bit 10 stehen laesst, schiebt Rot nach Gruen
 * hinueber: das Bild kam gruen gestreift heraus, und der Bildabzug hat
 * es auf Anhieb gezeigt. */
/* Welches Bild gerade gezeichnet wird.
 *
 * Meist das gespeicherte -- aber auf der Auswahlseite das gerade
 * betrachtete, denn dort soll man ja sehen, was man bekommt, bevor man
 * es nimmt.  ui_draw() setzt den Wert bei jedem Durchlauf. */
static uint8_t grund_wahl;

static int grund_an(void)
{
    return grund_wahl > 0u && grund_wahl < GRUND_STUFEN;
}

static uint16_t grund_punkt(int x, int y)
{
    const struct pic *p = &ui_pics[grund_wahl - 1u];
    unsigned i = (unsigned)(y >> 1) * PIC_PW + (unsigned)(x >> 1);
    uint16_t c = p->pal[p->px[i]];

    return (uint16_t)(((c >> 2) & 0x39E7u) + ((c >> 3) & 0x18E3u));
}

/* Die Hintergrundfarbe, die man einem Zeichner mitgibt: entweder
 * wirklich Schwarz, oder die Aufforderung, sich den Grund Punkt fuer
 * Punkt zu holen (COL_GRUND, siehe lcd.c). */
static uint16_t grund_bg(void)
{
    return grund_an() ? (uint16_t)COL_GRUND : (uint16_t)COL_BG;
}

/* "Leer machen" heisst mit Bild nicht mehr schwarz. */
static void grund_rect(int x0, int y0, int x1, int y1)
{
    if (grund_an()) {
        lcd_grund_rect(x0, y0, x1, y1);
    } else {
        lcd_rect(x0, y0, x1, y1, COL_BG);
    }
}

static const struct schema *sch(void)
{
    unsigned f = store()->farbe;

    return &schemata[f < FARBEN ? f : 0u];
}

#define COL_AKZENT  (sch()->akzent)
#define COL_SEL_BG  (sch()->akzent)
#define COL_ITEM    (sch()->item)
#define COL_LABEL   (sch()->label)
#define COL_STANDBY (sch()->standby)

/* One row per language.  The 8x8 font has no umlauts, so the German
 * strings spell them out -- "ZURUECK" rather than a box glyph. */
static const char *const text[LANG_COUNT][T_COUNT] = {
    /* LANG_DE */ {
        "CK865  CUSTOM", "GEWICHT", "AKKU",
        "TARA", "DOOM", "EINSTELLUNGEN", "VERLAUF", "STANDBY",
        "SPRACHE", "STANDBY NACH", "LAUTSTAERKE", "DOOM DETAIL", "ZURUECK",
        "AN", "AUS", "NIE", "MIN", "LEER",
        "FEIN", "GROB", "LEISE", "MITTEL", "LAUT",
        "STATUS", "GEBAUT", "ZEIT", "FLASH", "RAM", "STAPEL", "LAUF",
        "BILDER", "VERLAUF LOESCHEN", "OK?",
        "STARTMELODIE", "ABSCHALTMELODIE", "TASTE WECKT", "FARBE",
        "TUERKIS", "BERNSTEIN", "GRUEN", "MAGENTA", "ROT", "WEISS",
        "LAEDT", "RAD DREHT . TASTE FEUERT", "DAUER",
        "LADEN", "VOLL", "HELLIGKEIT", "DIMMEN NACH", "DOOM TON",
        "HINTERGRUND", "SEE", "STRAND", "BRUECKE",
        "NICHT BEIM LADEN",
    },
    /* LANG_EN */ {
        "CK865  CUSTOM", "WEIGHT", "BATTERY",
        "TARE", "DOOM", "SETTINGS", "HISTORY", "STANDBY",
        "LANGUAGE", "STANDBY AFTER", "VOLUME", "DOOM DETAIL", "BACK",
        "ON", "OFF", "NEVER", "MIN", "EMPTY",
        "FINE", "COARSE", "QUIET", "MEDIUM", "LOUD",
        "STATUS", "BUILT", "TIME", "FLASH", "RAM", "STACK", "UPTIME",
        "PICTURES", "CLEAR HISTORY", "OK?",
        "BOOT MELODY", "OFF MELODY", "KEY WAKES IT", "COLOUR",
        "TEAL", "AMBER", "GREEN", "MAGENTA", "RED", "WHITE",
        "LOADING", "KNOB TURNS . KEY FIRES", "DURATION",
        "CHARGING", "FULL", "BRIGHTNESS", "DIM AFTER", "DOOM SOUND",
        "WALLPAPER", "LAKE", "BEACH", "BRIDGE",
        "NOT WHILE CHARGING",
    },
};

const char *ui_text(int id)
{
    unsigned l = store()->lang < LANG_COUNT ? store()->lang : 0u;

    return (id >= 0 && id < T_COUNT) ? text[l][id] : "?";
}

static const uint8_t main_items[UI_ITEM_COUNT] = {
    T_TARE, T_DOOM, T_PICS, T_SETTINGS, T_HISTORY, T_STATUS, T_OFF,
};
static const uint8_t set_items[UI_SET_COUNT] = {
    T_LANG, T_LICHT, T_DIMMEN, T_STANDBY, T_FARBE, T_GRUND, T_SOUND,
    T_MELODIE, T_ABSCHALT, T_DOOM, T_DOOMTON, T_CLEAR, T_BACK,
};

/* Wer darf dastehen.
 *
 * Nur DOOM wird versteckt, und mit ihm sein Ton.  Alles andere ist
 * immer da -- eine Liste, bei der man raten muss, welche Eintraege
 * heute erscheinen, waere schlimmer als ein Eintrag zu viel. */
static int sichtbar_haupt(int id)
{
    return id != UI_ITEM_DOOM || !store()->doom_aus;
}

static int sichtbar_set(int id)
{
    return id != UI_SET_DOOMTON || !store()->doom_aus;
}

static int zaehle(int n, int (*sichtbar)(int))
{
    int i, k = 0;

    for (i = 0; i < n; i++) {
        if (sichtbar(i)) {
            k++;
        }
    }
    return k;
}

static int id_an(int n, int (*sichtbar)(int), int platz)
{
    int i, k = 0;

    for (i = 0; i < n; i++) {
        if (sichtbar(i) && k++ == platz) {
            return i;
        }
    }
    return n - 1;                      /* hinter dem Ende: der letzte */
}

static int platz_von(int n, int (*sichtbar)(int), int id)
{
    int i, k = 0;

    for (i = 0; i < n && i < id; i++) {
        if (sichtbar(i)) {
            k++;
        }
    }
    return k;
}

int ui_main_count(void) { return zaehle(UI_ITEM_COUNT, sichtbar_haupt); }
int ui_main_id(int platz) { return id_an(UI_ITEM_COUNT, sichtbar_haupt, platz); }
int ui_main_platz(int id) { return platz_von(UI_ITEM_COUNT, sichtbar_haupt, id); }
int ui_set_count(void) { return zaehle(UI_SET_COUNT, sichtbar_set); }
int ui_set_id(int platz) { return id_an(UI_SET_COUNT, sichtbar_set, platz); }
int ui_set_platz(int id) { return platz_von(UI_SET_COUNT, sichtbar_set, id); }

static int dirty = 1;

void ui_invalidate(void)
{
    dirty = 1;
}

/* "1234" -> "1.234 kg" style: value is in grams, one decimal of a gram is
 * more than this scale resolves, so grams it is. */
static void fmt_grams(char *out, int32_t grams)
{
    int neg = grams < 0;
    uint32_t v = (uint32_t)(neg ? -grams : grams);
    char tmp[12];
    int n = 0, i = 0;

    if (!v) {
        tmp[n++] = '0';
    }
    while (v) {
        tmp[n++] = (char)('0' + v % 10);
        v /= 10;
    }
    if (neg) {
        out[i++] = '-';
    }
    while (n--) {
        out[i++] = tmp[n];
    }
    out[i] = 0;
}

/* The battery ADC has not been located yet (notes/07), so a reading of 0
 * means "unknown" and says so rather than inventing a voltage. */
/* Die verbleibende Zeit bis zum Standby, als m:ss.
 *
 * Damit muss niemand raten, wann die Waage dunkel wird -- und man sieht
 * auch, dass ein Wiegen die Zeit wieder von vorn beginnen laesst.
 * Negativ heisst "nie": die Zeit steht in den Einstellungen auf aus. */
static void fmt_standby(char *out, int32_t s)
{
    int i = 0;
    int m;

    if (s < 0) {
        out[0] = 0;                    /* nie: gar nichts anzeigen */
        return;
    }
    if (s > 5999) {
        s = 5999;
    }
    m = (int)(s / 60);
    s %= 60;
    if (m >= 10) {
        out[i++] = (char)('0' + m / 10);
    }
    out[i++] = (char)('0' + m % 10);
    out[i++] = ':';
    out[i++] = (char)('0' + (int)s / 10);
    out[i++] = (char)('0' + (int)s % 10);
    out[i] = 0;
}

/* Von Volt auf Prozent.
 *
 * Eine Lithiumzelle ist kein Eimer: zwischen 4,2 und 3,7 V liegt die
 * Haelfte ihrer Ladung, zwischen 3,7 und 3,45 die naechsten vierzig
 * Prozent, und die letzten zehn fallen steil ab.  Eine gerade Linie von
 * 4,2 auf 3,0 waere darum die bequemste Luege -- sie zeigte bei halb
 * leerer Zelle 65 Prozent.  Stattdessen diese Stuetzstellen, zwischen
 * ihnen wird gerade interpoliert.
 *
 * Gemessen wird unter Last (25 bis 90 mA, je nach Licht), die Spannung
 * liegt also etwas unter der Ruhespannung -- die Anzeige ist damit eher
 * vorsichtig als zu optimistisch, und das ist die richtige Richtung. */
static const uint16_t akku_kurve[][2] = {
    { 4200u, 100u }, { 4100u, 90u }, { 4000u, 80u }, { 3950u, 70u },
    { 3870u,  60u }, { 3820u, 50u }, { 3790u, 40u }, { 3770u, 30u },
    { 3740u,  20u }, { 3680u, 15u }, { 3450u, 10u }, { 3000u,  0u },
};

static unsigned akku_prozent(uint32_t mv)
{
    unsigned i, n = sizeof akku_kurve / sizeof akku_kurve[0];

    if (mv >= akku_kurve[0][0]) {
        return 100u;
    }
    for (i = 1; i < n; i++) {
        uint32_t ob = akku_kurve[i - 1][0], un = akku_kurve[i][0];

        if (mv >= un) {
            uint32_t po = akku_kurve[i - 1][1], pu = akku_kurve[i][1];

            return (unsigned)(pu + (mv - un) * (po - pu) / (ob - un));
        }
    }
    return 0u;
}

static void fmt_prozent(char *out, uint32_t mv)
{
    unsigned p = akku_prozent(mv);
    int n = 0;

    if (!mv) {                         /* noch keine Messung */
        out[0] = 0;
        return;
    }
    if (p >= 100u) {
        out[n++] = '1';
        out[n++] = '0';
        out[n++] = '0';
    } else {
        if (p >= 10u) {
            out[n++] = (char)('0' + p / 10u);
        }
        out[n++] = (char)('0' + p % 10u);
    }
    out[n++] = '%';
    out[n] = 0;
}

static void fmt_mv(char *out, uint32_t mv)
{
    if (!mv) {
        out[0] = '-'; out[1] = '-'; out[2] = '.'; out[3] = '-';
        out[4] = '-'; out[5] = ' '; out[6] = 'V'; out[7] = 0;
        return;
    }
    char tmp[8];
    int n = 0, i = 0;
    uint32_t whole = mv / 1000u, frac = (mv % 1000u) / 10u;

    if (!whole) {
        tmp[n++] = '0';
    }
    while (whole) {
        tmp[n++] = (char)('0' + whole % 10);
        whole /= 10;
    }
    while (n--) {
        out[i++] = tmp[n];
    }
    out[i++] = '.';
    out[i++] = (char)('0' + frac / 10);
    out[i++] = (char)('0' + frac % 10);
    out[i++] = ' ';
    out[i++] = 'V';
    out[i] = 0;
}

/* Drawing without the flicker.
 *
 * Two things made the weight jump about.  Every value was painted by
 * first blanking its area and then writing the text, so for one transfer
 * the number was simply gone -- and the glyph routine already writes a
 * background colour under every pixel, which makes that blanking
 * unnecessary.  Only the tail still has to be cleared, the stretch the
 * old, longer number occupied.
 *
 * And the whole menu was redrawn on every reading, three rows of text
 * that had not changed.  Now each part remembers what it last put on the
 * glass and keeps quiet unless that differs.
 */
static char last_w[16], last_b[16], last_sb[8], last_p[8];
static int last_w_end, last_b_end, last_sb_x = LCD_W;
static int last_sel = -1, last_stable = -1;
static int last_chg = -1;

static int same(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static void copy(char *dst, const char *src)
{
    while ((*dst++ = *src++) != 0) {
    }
}

/* Rows of the main screen.  Five menu entries have to fit under the
 * weight on a 240-row panel, so the value sits higher and the list is
 * tighter than when there were three. */
/* No title line on the main screen: the weight is the title.  With the
 * row freed the number grew from 32 px to 48 (scale 6), which fits six
 * characters across the panel -- "5000 g" and anything lighter. */
/* Die Zeilenlage des Hauptbildes.
 *
 * Die Zahl traegt das Bild, also bekommt sie oben den ganzen Platz und
 * steht RECHTSBUENDIG -- so bleibt die Einerstelle an derselben Stelle,
 * wenn aus 99 ein 100 wird, und das Auge muss nicht springen.  Die
 * Einheit steht klein daneben, die Akkuzeile klein darunter, und ein
 * duenner Strich trennt den Wert von der Liste. */
#define ROW_TITLE   6                  /* Ueberschrift der Unterbilder */
#define ROW_WEIGHT  6                  /* Zelle der grossen Schrift: 56 */
#define WEIGHT_R    236                /* rechter Rand der Zahl */
#define ROW_BATT    68
#define ROW_RULE    90
#define ROW_LIST    94                 /* 94 + 6*21 + 17 = 237, der letzte
                                        * Eintrag passt gerade noch */
#define ROW_STEP    21

/* Ein Balken mit runden Ecken.
 *
 * Es gibt nur lcd_rect, also wird die Rundung aus Zeilen gebaut: die
 * obersten und untersten Zeilen sind links und rechts eingezogen.  Vier
 * Punkte Radius reichen, damit es weich wirkt, ohne Rechenaufwand. */
static void rund_balken(int x0, int y0, int x1, int y1, uint16_t c)
{
    static const uint8_t ein[4] = { 3u, 1u, 0u, 0u };
    int k;

    for (k = 0; k < 4; k++) {
        int d = ein[k];

        if (d) {
            lcd_rect(x0 + d, y0 + k, x1 - d, y0 + k, c);
            lcd_rect(x0 + d, y1 - k, x1 - d, y1 - k, c);
        }
    }
    lcd_rect(x0, y0 + 2, x1, y1 - 2, c);
}

/* Wo die Akkuspannung beginnt.  Links davon liegt die Beschriftung --
 * und beim Laden die Marke, die sich den Platz nimmt. */
#define BATT_WERT_X 96
#define BATT_PCT_R  190                /* rechte Kante der Prozentzahl */

/* Die Marke in der Akkuzeile.
 *
 * Ohne Ladegeraet steht dort schlicht die Beschriftung AKKU/BATTERY.
 * Haengt der Lader dran, wird daraus eine Pille in der Akzentfarbe mit
 * schwarzer Schrift darauf: "LADEN", solange geladen wird, und "VOLL" in
 * der Kontrastfarbe, sobald der Regler fertig ist.
 *
 * Die Pille traegt die kleine Schrift, nicht die der Menuezeilen -- nur
 * so passt auch das englische "CHARGING" noch vor den Wert: 56 Punkte
 * plus Rand gegen die 88 Punkte bis zur Spannung.  Auf diese Weise
 * braucht die Zeile keinen neuen Platz, die Spannung bleibt stehen, wo
 * sie stand, und der Countdown rechts auch. */
static void akku_marke(int charge)
{
    /* Erst den ganzen Platz links der Spannung frei machen: die Pille
     * ist breiter als die Beschriftung, und die Beschriftung laenger als
     * "VOLL". */
    grund_rect(4, ROW_BATT, BATT_WERT_X - 5,
               ROW_BATT + font_klein.zelle - 1);
    if (charge != 1 && charge != 2) {
        lcd_text_aa(8, ROW_BATT, ui_text(T_BATTERY), COL_LABEL, grund_bg(),
                    &font_klein);
        return;
    }
    {
        const char *t = ui_text(charge == 2 ? T_VOLL : T_LADEN);
        uint16_t c = (charge == 2) ? COL_STANDBY : COL_AKZENT;
        int br = lcd_text_aa_w(t, &font_mini);
        int y0 = ROW_BATT + (font_klein.zelle - font_mini.zelle) / 2;

        rund_balken(6, y0 - 1, 6 + br + 11, y0 + font_mini.zelle, c);
        lcd_text_aa(12, y0, t, COL_BG, c, &font_mini);
    }
}

/* Die Liste.
 *
 * Der ausgewaehlte Eintrag bekommt einen tuerkisen Balken mit runden
 * Ecken und schwarzer Schrift darauf -- das liest sich auf einen Blick,
 * anders als ein Pfeil davor.  Die uebrigen Zeilen loeschen ihren
 * eigenen Platz, damit beim Wandern der Auswahl nichts stehenbleibt. */
/* Eine Zeile der Liste.
 *
 * Der Standby-Eintrag ist farbig abgesetzt: er ist der einzige, der
 * etwas Endgueltiges tut -- danach ist die Anzeige dunkel und es
 * braucht einen Tastendruck.  Bernstein gegen das Tuerkis der uebrigen
 * Auswahl sagt das, ohne eine Warnung zu sein. */
/* Am Ladekabel ist STANDBY ausgegraut.
 *
 * Abschalten konnte man dort bis hierher sehr wohl -- die
 * Selbstabschaltung setzte am Kabel aus, der Eintrag im Menue aber
 * nicht.  Das ist dieselbe Entscheidung zweimal, und sie muss zweimal
 * gleich ausfallen.  Grau statt verschwunden: ein Eintrag, der je nach
 * Kabel da ist und wieder weg, laesst die Liste springen und man greift
 * daneben.  Grau sagt "geht gerade nicht" und laesst alles an seinem
 * Platz.
 *
 * Gesetzt wird das aus draw_main, wie confirm_armed -- listen_zeile
 * bekommt den Zustand der Waage nicht mit. */
static int standby_grau;

static void listen_zeile(int y, int id, int gewaehlt)
{
    int ob = y - 3, un = y + font_klein.zelle + 1;
    int tot = (id == T_OFF) && standby_grau;
    uint16_t akzent = tot ? COL_LABEL
                    : (id == T_OFF) ? COL_STANDBY : COL_SEL_BG;

    if (gewaehlt) {
        rund_balken(6, ob, LCD_W - 7, un, akzent);
        grund_rect(0, ob, 5, un);
        grund_rect(LCD_W - 6, ob, LCD_W - 1, un);
        lcd_text_aa(18, y, ui_text(id), COL_SEL_FG, akzent, &font_klein);
        if (tot) {
            /* Der Grund, gleich daneben.
             *
             * Grau allein sagt "geht nicht", aber nicht warum, und
             * ausgerechnet beim Laden sucht man den Fehler erst bei
             * sich.  Darum steht er auf dem Balken, sobald die Zeile
             * gewaehlt ist -- in der unausgewaehlten Liste nicht, die
             * soll ruhig bleiben.
             *
             * Rechtsbuendig in der kleinen Schrift und nur, wenn er
             * wirklich neben den Namen passt: lieber kein Hinweis als
             * zwei Woerter uebereinander.
             *
             * In derselben Farbe wie der Name, nicht blasser.  Ein
             * halbtransparenter Hinweis sieht aufgeraeumter aus und war
             * auf dem Abzug deutlich schwaecher als der Name -- aber er
             * ist das Einzige, was den grauen Balken erklaert, und wer
             * ihn sucht, sucht ihn genau dann, wenn er ihn nicht
             * findet. */
            const char *t = ui_text(T_NICHT_LADEN);
            int br = lcd_text_aa_w(t, &font_mini);
            int x = LCD_W - 16 - br;
            int ym = y + (font_klein.zelle - font_mini.zelle) / 2;

            if (x > 18 + lcd_text_aa_w(ui_text(id), &font_klein) + 10) {
                lcd_text_aa(x, ym, t, COL_SEL_FG, akzent, &font_mini);
            }
        }
    } else {
        grund_rect(0, ob, LCD_W - 1, un);
        lcd_text_aa(18, y, ui_text(id),
                    tot ? COL_LABEL
                        : (id == T_OFF) ? COL_STANDBY : COL_ITEM, grund_bg(),
                    &font_klein);
    }
}

/* Darf der Eintrag etwas tun?  front.c fragt hier, damit die Antwort
 * nicht zweimal dasteht -- grau gezeichnet und trotzdem wirksam waere
 * schlimmer als gar nicht grau. */
int ui_main_tot(int id)
{
    return id == UI_ITEM_OFF && standby_grau;
}

/* Die Liste.
 *
 * vorher ist die zuletzt gezeichnete Auswahl, oder -1 fuer "alles neu".
 * Beim Scrollen aendern sich genau ZWEI Zeilen; vorher wurden alle
 * sieben neu gemalt, und das sah man als kurzes Flackern ueber die
 * ganze Liste.  Jetzt werden nur die beiden angefasst. */
static void draw_list(int n, const uint8_t *ids, int sel, int y0, int vorher)
{
    int i;

    if (vorher < 0 || vorher >= n) {
        for (i = 0; i < n; i++) {
            listen_zeile(y0 + i * ROW_STEP, ids[i], i == sel);
        }
        return;
    }
    if (vorher != sel) {
        listen_zeile(y0 + vorher * ROW_STEP, ids[vorher], 0);
    }
    listen_zeile(y0 + sel * ROW_STEP, ids[sel], 1);
}

static int confirm_armed;          /* set from draw_settings each time */

/* Die Werte eines Eintrags als Leiter.
 *
 * Jeder stellbare Eintrag ist eine Folge von Werten in genau der
 * Reihenfolge, in der sie auf dem Glas stehen: links der kleinere,
 * rechts der groessere.  Diese Funktionen sind die einzige Stelle, die
 * diese Reihenfolge kennt -- gezeichnet und gestellt wird durch
 * dieselbe Leiter.  Vorher stand die Ordnung zweimal da, einmal hier
 * und einmal in front.c beim Tastendruck; beim Umsortieren der Liste
 * waere sie auseinandergelaufen. */
static int set_anzahl(int which)
{
    switch (which) {
    case UI_SET_LANG:     return LANG_COUNT;
    case UI_SET_HELL:     return HELL_STUFEN;
    case UI_SET_DIMMEN:   return DIM_STUFEN;
    case UI_SET_STANDBY:  return STANDBY_MAX + 1;   /* 1..5 Minuten, nie */
    case UI_SET_FARBE:    return FARBEN;
    /* Der Hintergrund hat eine eigene Seite: dort sieht man das Bild,
     * statt seinen Namen zu lesen.  Hier steht nur, was gewaehlt ist. */
    case UI_SET_SOUND:    return 4;
    case UI_SET_MELODIE:  return 2;
    case UI_SET_ABSCHALT: return 2;
    case UI_SET_DOOM:     return 2;
    case UI_SET_DOOMTON:  return 2;
    default:              return 0;    /* LOESCHEN und ZURUECK */
    }
}

static int in_stufen(const uint8_t *tab, int n, unsigned wert, int std)
{
    int i;

    for (i = 0; i < n; i++) {
        if (tab[i] == wert) {
            return i;
        }
    }
    return std;
}

static int set_index(int which)
{
    const struct store *st = store();

    switch (which) {
    case UI_SET_LANG:     return st->lang < LANG_COUNT ? st->lang : 0;
    case UI_SET_HELL:     return in_stufen(hell_stufen, HELL_STUFEN,
                                           store_hell(), HELL_STUFEN - 1);
    case UI_SET_DIMMEN:   return in_stufen(dim_stufen, DIM_STUFEN,
                                           store_dim(), 1);
    /* Die Minuten stehen aufsteigend, "nie" ganz rechts: unendlich
     * lange warten ist der groesste Wert, nicht der kleinste. */
    case UI_SET_STANDBY:  return st->standby_min ? st->standby_min - 1
                                                 : STANDBY_MAX;
    case UI_SET_FARBE:    return st->farbe < FARBEN ? st->farbe : 0;
    case UI_SET_SOUND:    return st->sound < 4u ? st->sound : 3;
    case UI_SET_MELODIE:  return st->mel_start ? 1 : 0;
    case UI_SET_ABSCHALT: return st->mel_aus ? 1 : 0;
    case UI_SET_DOOM:     return st->doom_aus ? 0 : 1;
    case UI_SET_DOOMTON:  return st->doom_ton ? 1 : 0;
    default:              return 0;
    }
}

static void set_stelle(int which, int idx)
{
    struct store *st = store();

    switch (which) {
    case UI_SET_LANG:     st->lang = (uint8_t)idx; break;
    case UI_SET_HELL:     st->hell = hell_stufen[idx]; break;
    case UI_SET_DIMMEN:   st->dim_s = dim_stufen[idx]; break;
    case UI_SET_STANDBY:  st->standby_min =
                              (uint8_t)(idx < STANDBY_MAX ? idx + 1 : 0);
                          break;
    case UI_SET_FARBE:    st->farbe = (uint8_t)idx; break;
    case UI_SET_SOUND:    st->sound = (uint8_t)idx; break;
    case UI_SET_MELODIE:  st->mel_start = (uint8_t)idx; break;
    case UI_SET_ABSCHALT: st->mel_aus = (uint8_t)idx; break;
    case UI_SET_DOOM:     st->doom_aus = (uint8_t)(idx ? 0 : 1); break;
    case UI_SET_DOOMTON:  st->doom_ton = (uint8_t)idx; break;
    default:              break;
    }
}

void ui_setting_weiter(int which)
{
    int n = set_anzahl(which);

    if (n > 0) {
        set_stelle(which, (set_index(which) + 1) % n);
    }
}

/* "2 MIN" und "20 S" -- die Einheit kommt aus der Sprachtabelle, die
 * Zahl ist einstellig beziehungsweise zweistellig, mehr braucht es
 * nicht. */
static void fmt_min(char *out, unsigned n)
{
    const char *m = ui_text(T_MIN);

    out[0] = (char)('0' + n);
    out[1] = ' ';
    out[2] = m[0];
    out[3] = m[1];
    out[4] = m[2];
    out[5] = 0;
}

static void fmt_sek(char *out, unsigned n)
{
    out[0] = (char)('0' + n / 10u);
    out[1] = (char)('0' + n % 10u);
    out[2] = ' ';
    out[3] = 'S';
    out[4] = 0;
}

static void set_text(char *out, int which, int idx)
{
    out[0] = 0;
    switch (which) {
    case UI_SET_LANG:
        out[0] = idx == LANG_EN ? 'E' : 'D';
        out[1] = idx == LANG_EN ? 'N' : 'E';
        out[2] = 0;
        break;
    case UI_SET_HELL: {
        unsigned h = hell_stufen[idx];

        if (h >= 100u) {
            copy(out, "100%");
        } else {
            out[0] = (char)('0' + h / 10u);
            out[1] = (char)('0' + h % 10u);
            out[2] = '%';
            out[3] = 0;
        }
        break;
    }
    case UI_SET_DIMMEN: {
        unsigned d = dim_stufen[idx];

        if (d == DIM_NIE) {
            copy(out, ui_text(T_NEVER));
        } else if (d >= 60u) {
            fmt_min(out, d / 60u);
        } else {
            fmt_sek(out, d);
        }
        break;
    }
    case UI_SET_STANDBY:
        if (idx < STANDBY_MAX) {
            fmt_min(out, (unsigned)idx + 1u);
        } else {
            copy(out, ui_text(T_NEVER));
        }
        break;
    case UI_SET_FARBE: {
        static const uint8_t namen[FARBEN] = { T_F0, T_F1, T_F2, T_F3,
                                               T_F4, T_F5 };

        copy(out, ui_text(namen[idx]));
        break;
    }
    case UI_SET_GRUND:
        /* Die Nummer, nicht der Name.  Welches Bild hinter einer Nummer
         * steckt, zeigt die Auswahlseite -- und wenn die Bilder einmal
         * getauscht werden, stimmt eine Nummer weiter, ein Name nicht. */
        if (idx <= 0) {
            copy(out, ui_text(T_OFF_VAL));
        } else {
            out[0] = (char)('0' + idx);
            out[1] = 0;
        }
        break;
    case UI_SET_SOUND: {
        /* Vier Stufen, nicht an und aus: die Lautstaerke ist das
         * Tastverhaeltnis am Piezo (plat_hs6621.c, snd_duty). */
        static const uint8_t namen[4] = { T_OFF_VAL, T_QUIET, T_MEDIUM,
                                          T_LOUD };

        copy(out, ui_text(namen[idx]));
        break;
    }
    case UI_SET_MELODIE:
    case UI_SET_ABSCHALT:
    case UI_SET_DOOM:
    case UI_SET_DOOMTON:
        copy(out, ui_text(idx ? T_ON : T_OFF_VAL));
        break;
    default:
        break;
    }
}

/* Die Einstellungen.
 *
 * Mehr Eintraege als Zeilen: das Fenster wandert nur, wenn die Auswahl
 * sonst herauslaufen wuerde -- bei elf Eintraegen und zehn Zeilen also
 * genau einmal, ganz unten.  Ein Fenster, das die Auswahl mittig haelt
 * (so macht es der Verlauf), haette die Liste schon in der Mitte
 * springen lassen, fuer einen einzigen verdeckten Eintrag.
 *
 * Gerufen wird bei JEDEM Durchlauf, nicht nur wenn die Auswahl wandert:
 * ein gerade geaenderter Wert -- oder das "OK?" des Loesch-Eintrags --
 * muss sofort erscheinen.  Darum merkt sich jede Zeile, was zuletzt auf
 * dem Glas stand, und schweigt, wenn sich nichts geaendert hat.  Ohne
 * das wuerden zehn Zeilen je Durchlauf neu gemalt, und das ist als
 * Flackern zu sehen. */
#define SET_ZEILEN 10

static void draw_settings(const struct ui_state *s, int voll)
{
    static char zuletzt[SET_ZEILEN][34];
    static uint8_t zuletzt_gew[SET_ZEILEN];
    static int erste, zuletzt_erste = -1;
    char vor[12], jetzt[12], nach[12], schl[34];
    int i;

    confirm_armed = s->confirm && ui_set_id(s->selected) == UI_SET_CLEAR;
    if (s->selected < erste) {
        erste = s->selected;
    }
    if (s->selected >= erste + SET_ZEILEN) {
        erste = s->selected - SET_ZEILEN + 1;
    }
    if (erste > ui_set_count() - SET_ZEILEN) {
        erste = ui_set_count() - SET_ZEILEN;
    }
    if (erste < 0) {
        erste = 0;
    }
    if (erste != zuletzt_erste) {
        zuletzt_erste = erste;
        voll = 1;                      /* alles wandert, alles neu */
    }
    for (i = 0; i < SET_ZEILEN; i++) {
        int k = ui_set_id(erste + i);
        int y = ROW_TITLE + 26 + i * ROW_STEP;
        int ob = y - 3, un = y + font_klein.zelle + 1;
        int gew = (erste + i == s->selected);
        uint16_t bg = gew ? COL_SEL_BG : COL_BG;
        uint16_t fg = gew ? COL_SEL_FG : COL_ITEM;
        uint16_t blass = gew ? misch(COL_SEL_FG, COL_SEL_BG) : COL_LABEL;
        int n = set_anzahl(k), idx = set_index(k);
        int wv, wj, wn, x, ym, a = 0, b;

        if (erste + i >= ui_set_count()) {
            /* Weniger Eintraege als Zeilen: den Rest ausraeumen. */
            if (!voll && !zuletzt_gew[i] && !zuletzt[i][0]) {
                continue;
            }
            lcd_rect(0, ob, LCD_W - 1, un, COL_BG);
            zuletzt[i][0] = 0;
            zuletzt_gew[i] = 0;
            continue;
        }
        vor[0] = jetzt[0] = nach[0] = 0;
        if (k == UI_SET_CLEAR) {
            /* Nichts, bis es scharf ist: eine Liste auf einen einzigen
             * Tastendruck zu verlieren waere zu leicht. */
            copy(jetzt, confirm_armed ? ui_text(T_SURE) : "");
        } else if (k == UI_SET_GRUND) {
            set_text(jetzt, k, (int)store()->grund);
        } else if (n > 0) {
            set_text(jetzt, k, idx);
            if (idx > 0) {
                set_text(vor, k, idx - 1);
            }
            if (idx + 1 < n) {
                set_text(nach, k, idx + 1);
            }
        }
        for (b = 0; vor[b]; b++) {
            schl[a++] = vor[b];
        }
        schl[a++] = 1;
        for (b = 0; jetzt[b]; b++) {
            schl[a++] = jetzt[b];
        }
        schl[a++] = 1;
        for (b = 0; nach[b]; b++) {
            schl[a++] = nach[b];
        }
        schl[a] = 0;
        if (!voll && same(schl, zuletzt[i]) && gew == (int)zuletzt_gew[i]) {
            continue;                  /* unveraendert: nicht anfassen */
        }
        copy(zuletzt[i], schl);
        zuletzt_gew[i] = (uint8_t)gew;
        if (gew) {
            rund_balken(6, ob, LCD_W - 7, un, COL_SEL_BG);
            lcd_rect(0, ob, 5, un, COL_BG);
            lcd_rect(LCD_W - 6, ob, LCD_W - 1, un, COL_BG);
        } else {
            lcd_rect(0, ob, LCD_W - 1, un, COL_BG);
        }
        lcd_text_aa(18, y, ui_text(set_items[k]), fg, bg, &font_klein);
        /* Die Leiter rechts: der vorige Wert klein und blass, der
         * jetzige gross, der naechste wieder klein und blass.  An den
         * Enden fehlt die jeweilige Seite -- so sieht man ohne eine
         * zweite Anzeige, dass es dort nicht weitergeht. */
        wv = vor[0] ? lcd_text_aa_w(vor, &font_mini) : 0;
        wj = jetzt[0] ? lcd_text_aa_w(jetzt, &font_klein) : 0;
        wn = nach[0] ? lcd_text_aa_w(nach, &font_mini) : 0;
        x = LCD_W - 20 - wv - wj - wn - (wv ? 7 : 0) - (wn ? 7 : 0);
        ym = y + (font_klein.zelle - font_mini.zelle) / 2;
        if (wv) {
            lcd_text_aa(x, ym, vor, blass, bg, &font_mini);
            x += wv + 7;
        }
        if (wj) {
            lcd_text_aa(x, y, jetzt, gew ? COL_SEL_FG : COL_AKZENT, bg,
                        &font_klein);
            x += wj + 7;
        }
        if (wn) {
            lcd_text_aa(x, ym, nach, blass, bg, &font_mini);
        }
    }
}

/* The two helpers below are defined further down, with the status
 * screen that first needed them. */
static char *fmt_u(char *out, uint32_t v);
static void fmt_hms(char *out, uint32_t sec);

/* One line per weighing, newest first.
 *
 * Three columns: what was recorded, what the scale saw while the thing
 * lay there, and when.  The extremes are the useful part -- they say
 * whether a reading had settled or was still swinging when the thing
 * came off. */
/* Der Verlauf.
 *
 * Vorher standen acht Zeilen starr untereinander, jede mit vier Zahlen
 * ohne Ueberschrift -- man musste wissen, was wo steht.  Jetzt:
 *
 *   - eine Kopfzeile benennt die Spalten
 *   - das Gewicht steht rechtsbuendig in seiner Spalte, damit die
 *     Einerstellen untereinander liegen und sich die Werte vergleichen
 *     lassen
 *   - die ausgewaehlte Zeile liegt auf dem Akzentbalken, und nur FUER
 *     SIE werden Hoechst- und Tiefstwert gezeigt: vier Zahlen je Zeile
 *     sind zu viel zum Lesen, eine Zeile mit Einzelheiten ist genug
 *   - es wird gescrollt: sechs Zeilen auf einmal, das Fenster wandert
 *     mit der Auswahl, und rechts zeigt ein Balken, wo man im Ganzen
 *     steht
 *
 * Neueste zuerst, denn danach sucht man. */
#define HIST_ZEILEN 6
#define HIST_Y0     46
#define HIST_STEP   21

static void draw_history(const struct ui_state *s)
{
    const struct store *st = store();
    char buf[24], b2[24];
    int i, n = st->n_hist, sel, erste;

    if (!n) {
        lcd_rect(0, 28, LCD_W - 1, LCD_H - 1, COL_BG);
        lcd_text_aa(16, 100, ui_text(T_EMPTY), COL_LABEL, COL_BG,
                    &font_klein);
        return;
    }
    sel = s->selected;
    if (sel >= n) {
        sel = n - 1;
    }
    if (sel < 0) {
        sel = 0;
    }
    erste = sel - HIST_ZEILEN / 2;     /* die Auswahl moeglichst mittig */
    if (erste > n - HIST_ZEILEN) {
        erste = n - HIST_ZEILEN;
    }
    if (erste < 0) {
        erste = 0;
    }

    /* Kopfzeile */
    lcd_rect(0, 28, LCD_W - 1, HIST_Y0 - 1, COL_BG);
    lcd_text_aa(10, 28, ui_text(T_WEIGHT), COL_LABEL, COL_BG, &font_mini);
    lcd_text_aa(150, 28, ui_text(T_TIME), COL_LABEL, COL_BG, &font_mini);
    lcd_text_aa(226, 28, ui_text(T_DUR), COL_LABEL, COL_BG, &font_mini);
    lcd_rect(8, 42, LCD_W - 9, 42, COL_RULE);

    for (i = 0; i < HIST_ZEILEN; i++) {
        int k = erste + i;
        int y = HIST_Y0 + i * HIST_STEP;
        int ob = y - 2, un = y + font_klein.zelle;
        int gew = (k == sel);
        uint16_t bg = gew ? COL_SEL_BG : COL_BG;
        uint16_t fg = gew ? COL_SEL_FG : COL_ITEM;
        int idx;
        const struct hist_entry *e;
        char *p;

        if (k >= n) {
            lcd_rect(0, ob, LCD_W - 1, un, COL_BG);
            continue;
        }
        idx = (st->next_hist - 1 - k + 2 * STORE_HISTORY) % STORE_HISTORY;
        e = &st->hist[idx];
        if (gew) {
            rund_balken(6, ob, LCD_W - 7, un, COL_SEL_BG);
            lcd_rect(0, ob, 5, un, COL_BG);
            lcd_rect(LCD_W - 6, ob, LCD_W - 1, un, COL_BG);
        } else {
            lcd_rect(0, ob, LCD_W - 1, un, COL_BG);
        }
        /* laufende Nummer, 1 ist die neueste */
        p = fmt_u(buf, (uint32_t)(k + 1));
        *p++ = '.';
        *p = 0;
        lcd_text_aa(12, y, buf, gew ? COL_SEL_FG : COL_LABEL, bg,
                    &font_klein);
        /* Gewicht rechtsbuendig */
        fmt_grams(buf, e->grams);
        copy(b2, buf);
        p = b2;
        while (*p) {
            p++;
        }
        *p++ = ' ';
        *p++ = 'g';
        *p = 0;
        lcd_text_aa(136 - lcd_text_aa_w(b2, &font_klein), y, b2, fg, bg,
                    &font_klein);
        fmt_hms(buf, e->at_s);
        lcd_text_aa(150, y + 1, buf, gew ? COL_SEL_FG : COL_LABEL, bg,
                    &font_mini);
        p = fmt_u(buf, e->dur_s);
        *p++ = ' ';
        *p++ = 's';
        *p = 0;
        lcd_text_aa(292 - lcd_text_aa_w(buf, &font_mini), y + 1, buf,
                    gew ? COL_SEL_FG : COL_LABEL, bg, &font_mini);
    }

    /* Einzelheiten zur Auswahl, unten */
    {
        int y = HIST_Y0 + HIST_ZEILEN * HIST_STEP + 6;
        int idx = (st->next_hist - 1 - sel + 2 * STORE_HISTORY) % STORE_HISTORY;
        const struct hist_entry *e = &st->hist[idx];
        char *p;

        lcd_rect(0, y, LCD_W - 1, LCD_H - 1, COL_BG);
        lcd_rect(8, y, LCD_W - 9, y, COL_RULE);
        buf[0] = '^';                  /* der hoechste Wert waehrend der Wiegung */
        fmt_grams(buf + 1, e->peak);
        p = buf;
        while (*p) {
            p++;
        }
        *p++ = ' ';
        *p++ = 'g';
        *p = 0;
        lcd_text_aa(12, y + 6, buf, COL_AKZENT, COL_BG, &font_klein);
        b2[0] = 'v';                   /* und der tiefste */
        fmt_grams(b2 + 1, e->low);
        p = b2;
        while (*p) {
            p++;
        }
        *p++ = ' ';
        *p++ = 'g';
        *p = 0;
        lcd_text_aa(120, y + 6, b2, COL_AKZENT, COL_BG, &font_klein);
    }

    /* Balken rechts: wo man im Ganzen steht */
    if (n > HIST_ZEILEN) {
        int hoch = HIST_ZEILEN * HIST_STEP;
        int len = hoch * HIST_ZEILEN / n;
        int oben = HIST_Y0 + hoch * erste / n;

        if (len < 8) {
            len = 8;
        }
        lcd_rect(LCD_W - 4, HIST_Y0, LCD_W - 3, HIST_Y0 + hoch - 1, COL_RULE);
        lcd_rect(LCD_W - 4, oben, LCD_W - 3, oben + len - 1, COL_AKZENT);
    }
}

/* Plain unsigned decimal; the firmware has no printf. */
static char *fmt_u(char *out, uint32_t v)
{
    char tmp[12];
    int n = 0;

    do {
        tmp[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v);
    while (n) {
        *out++ = tmp[--n];
    }
    *out = 0;
    return out;
}

/* "153K/211K": what the image takes and what is left. */
static void fmt_pair_kb(char *out, uint32_t a, uint32_t b)
{
    out = fmt_u(out, (a + 512u) / 1024u);
    *out++ = 'K';
    *out++ = '/';
    out = fmt_u(out, (b + 512u) / 1024u);
    *out++ = 'K';
    *out = 0;
}

static void fmt_hms(char *out, uint32_t sec)
{
    uint32_t h = sec / 3600u, m = (sec / 60u) % 60u, t = sec % 60u;

    out = fmt_u(out, h);
    *out++ = ':';
    *out++ = (char)('0' + m / 10u);
    *out++ = (char)('0' + m % 10u);
    *out++ = ':';
    *out++ = (char)('0' + t / 10u);
    *out++ = (char)('0' + t % 10u);
    *out = 0;
}

/* What the thing is made of.  The sizes come in through ui_state because
 * they are linker symbols of the firmware that links this file, not of
 * this file itself. */
static void draw_info(const struct ui_state *s)
{
    char buf[24];
    int y = 32;

    lcd_text_aa(8, y, ui_text(T_BUILT), COL_LABEL, COL_BG, &font_klein);
    lcd_text_aa(128, y, __DATE__, COL_VALUE, COL_BG, &font_klein);
    y += 24;
    lcd_text_aa(8, y, ui_text(T_TIME), COL_LABEL, COL_BG, &font_klein);
    lcd_text_aa(128, y, __TIME__, COL_VALUE, COL_BG, &font_klein);
    y += 24;
    lcd_text_aa(8, y, ui_text(T_FLASH), COL_LABEL, COL_BG, &font_klein);
    fmt_pair_kb(buf, s->flash_used, s->flash_free);
    lcd_text_aa(128, y, buf, COL_VALUE, COL_BG, &font_klein);
    y += 24;
    lcd_text_aa(8, y, ui_text(T_RAM), COL_LABEL, COL_BG, &font_klein);
    fmt_pair_kb(buf, s->ram_core, s->ram_free);
    lcd_text_aa(128, y, buf, COL_VALUE, COL_BG, &font_klein);
    y += 24;
    lcd_text_aa(8, y, ui_text(T_STACK), COL_LABEL, COL_BG, &font_klein);
    fmt_u(buf, s->stack_used);
    lcd_text_aa(128, y, buf, COL_VALUE, COL_BG, &font_klein);
    y += 24;
    lcd_text_aa(8, y, ui_text(T_UPTIME), COL_LABEL, COL_BG, &font_klein);
    fmt_hms(buf, s->uptime_s);
    lcd_text_aa(128, y, buf, COL_VALUE, COL_BG, &font_klein);
    y += 24;
    lcd_text_aa(8, y, ui_text(T_BATTERY), COL_LABEL, COL_BG, &font_klein);
    fmt_mv(buf, s->battery_mv);
    lcd_text_aa(128, y, buf, COL_VALUE, COL_BG, &font_klein);

    lcd_rect(0, 208, LCD_W - 1, 229, COL_SEL_BG);
    lcd_text_aa(16, 212, ">", COL_SEL_FG, COL_SEL_BG, &font_klein);
    lcd_text_aa(40, 212, ui_text(T_BACK), COL_SEL_FG, COL_SEL_BG, &font_klein);
}

void ui_pic(int idx)
{
    const struct pic *p;

    if (idx < 0 || idx >= UI_PIC_COUNT) {
        return;
    }
    p = &ui_pics[idx];
    if (p->kind) {
        lcd_blit_pal8(p->px, p->pal);
    } else {
        lcd_blit_rle(p->runs, p->n);
    }
}

/* Die Auswahlseite fuer den Hintergrund.
 *
 * Gezeigt wird nicht der Name, sondern das Bild -- und zwar genau so,
 * wie es spaeter hinter der Anzeige liegt, also schon abgedunkelt.  Wer
 * die Bilder einmal austauscht, muss darum nichts umbenennen: man
 * sieht, was man bekommt.
 *
 * Oben die Ueberschrift und unten die Nummer, beide auf einem Balken,
 * damit sie auf jedem Bild lesbar bleiben -- ueber einem hellen Himmel
 * ist auch weisse Schrift nicht mehr sicher. */
static void draw_grund(const struct ui_state *s)
{
    char b[8];
    const char *t = ui_text(T_GRUND);
    int br;

    if (grund_an()) {
        lcd_grund_rect(0, 0, LCD_W - 1, LCD_H - 1);
    } else {
        lcd_fill(COL_BG);
    }
    br = lcd_text_aa_w(t, &font_klein);
    rund_balken(6, 4, 6 + br + 23, 4 + font_klein.zelle + 5, COL_SEL_BG);
    lcd_text_aa(18, 7, t, COL_SEL_FG, COL_SEL_BG, &font_klein);

    if (s->selected <= 0) {
        copy(b, ui_text(T_OFF_VAL));
    } else {
        b[0] = (char)('0' + s->selected);
        b[1] = ' ';
        b[2] = '/';
        b[3] = ' ';
        b[4] = (char)('0' + GRUND_STUFEN - 1);
        b[5] = 0;
    }
    br = lcd_text_aa_w(b, &font_klein);
    rund_balken((LCD_W - br) / 2 - 12, LCD_H - 2 - font_klein.zelle - 5,
                (LCD_W + br) / 2 + 12, LCD_H - 2, COL_SEL_BG);
    lcd_text_aa((LCD_W - br) / 2, LCD_H - 5 - font_klein.zelle, b,
                COL_SEL_FG, COL_SEL_BG, &font_klein);
}

void ui_draw(const struct ui_state *s)
{
    char buf[16];
    static int last_screen = -1;

    if (s->screen != last_screen) {
        last_screen = s->screen;
        dirty = 1;
    }
    if (dirty && (s->screen == UI_PICS || s->screen == UI_GRUND)) {
        dirty = 0;                     /* the picture covers everything */
        last_sel = -1;
    }
    /* Auf der Auswahlseite zaehlt, was gerade betrachtet wird. */
    grund_wahl = (s->screen == UI_GRUND && s->selected >= 0)
               ? (uint8_t)s->selected : store()->grund;
    lcd_grund_quelle(grund_an() ? grund_punkt : 0);
    if (dirty) {
        if (s->screen == UI_MAIN && grund_an()) {
            lcd_grund_rect(0, 0, LCD_W - 1, LCD_H - 1);
        } else {
            lcd_fill(COL_BG);
        }
        last_w[0] = last_b[0] = last_sb[0] = last_p[0] = 0;   /* nichts mehr
                                                 * auf dem Glas */
        last_w_end = last_b_end = 0;
        last_sb_x = LCD_W;
        last_sel = -1;
        last_stable = -1;
        if (s->screen == UI_MAIN) {
            last_chg = s->charge;
            akku_marke(s->charge);
            /* Der Trennstrich ist auf Schwarz gerade noch zu ahnen --
             * das ist gewollt.  Auf einem Foto ist er gar nicht mehr da
             * und sieht aus wie ein Fehler, also wird er dort heller. */
            lcd_rect(8, ROW_RULE, LCD_W - 9, ROW_RULE,
                     grund_an() ? COL_LABEL : COL_RULE);
        } else {
            lcd_text_aa(8, ROW_TITLE,
                     ui_text(s->screen == UI_SETTINGS ? T_SETTINGS
                           : s->screen == UI_INFO     ? T_STATUS
                                                      : T_HISTORY),
                        COL_TITLE, COL_BG, &font_klein);
            lcd_rect(0, 20, LCD_W - 1, 21, COL_RULE);
        }
        dirty = 0;
    }

    if (s->screen == UI_SETTINGS) {
        /* Every time, not only when the selection moves: a value that
         * was just changed -- or the "sure?" of the clear entry -- has
         * to appear at once, and the whole screen is six rows of text. */
        int voll = (last_sel < 0);   /* der Bildschirm wurde geloescht */

        last_sel = s->selected;
        draw_settings(s, voll);
        return;
    }
    if (s->screen == UI_HISTORY) {
        if (s->selected != last_sel) {
            last_sel = s->selected;
            draw_history(s);
        }
        return;
    }
    if (s->screen == UI_INFO) {
        draw_info(s);                  /* the clock in it keeps moving */
        return;
    }
    if (s->screen == UI_PICS) {
        if (s->selected != last_sel) {
            last_sel = s->selected;
            ui_pic(s->selected);
        }
        return;
    }
    if (s->screen == UI_GRUND) {
        if (s->selected != last_sel) {
            last_sel = s->selected;
            draw_grund(s);
        }
        return;
    }

    fmt_grams(buf, s->grams);
    if (!same(buf, last_w) || s->stable != last_stable) {
        /* Rechtsbuendig: die Einerstelle bleibt stehen, wenn die Zahl
         * eine Stelle laenger wird.  Davor wird der frei gewordene
         * Platz geloescht -- die Schrift malt nur ihren eigenen
         * Vorschub aus, und der wandert ja mit. */
        int br = lcd_text_aa_w(buf, &font_gross);
        int x0 = WEIGHT_R - br;
        uint16_t fg = COL_VALUE;       /* immer weiss, siehe unten */

        if (x0 < 4) {
            x0 = 4;
        }
        if (x0 > last_w_end) {         /* die Zahl wurde kuerzer */
            grund_rect(last_w_end, ROW_WEIGHT, x0 - 1,
                       ROW_WEIGHT + font_gross.zelle - 1);
        }
        lcd_text_aa(x0, ROW_WEIGHT, buf, fg, grund_bg(), &font_gross);
        /* Ein feiner Akzentstrich genau unter der Zahl -- und er ist
         * zugleich die Vertrauensanzeige.
         *
         * Die ZAHL bleibt immer weiss.  Sie grau werden zu lassen,
         * solange der Wert zappelt, war der erste Versuch, sah aber
         * nach Fehler aus statt nach Zwischenstand -- und ausgerechnet
         * beim Ablesen will man den besten Kontrast.  Also sagt es der
         * Strich: in der Akzentfarbe steht der Wert, dunkel heisst, er
         * bewegt sich noch.  Er waechst und schrumpft mit der Zahl und
         * gibt ihr zugleich einen Boden.  Darueber hinaus wird
         * geloescht, damit nichts stehenbleibt, wenn die Zahl
         * kuerzer wird. */
        grund_rect(4, ROW_WEIGHT + font_gross.zelle + 2, x0 - 1,
                   ROW_WEIGHT + font_gross.zelle + 3);
        lcd_rect(x0, ROW_WEIGHT + font_gross.zelle + 2, WEIGHT_R - 1,
                 ROW_WEIGHT + font_gross.zelle + 3,
                 s->stable ? COL_AKZENT : COL_RULE);
        /* Die Einheit klein daneben, in der Akzentfarbe -- sie wandert
         * nicht mit und wird nur beim Farbwechsel neu gesetzt. */
        if (s->stable != last_stable) {
            lcd_text_aa(WEIGHT_R + 8, ROW_WEIGHT + font_gross.zelle
                        - font_klein.zelle - 4, "g", COL_AKZENT, grund_bg(),
                        &font_klein);
        }
        last_w_end = x0;
        last_stable = s->stable;
        copy(last_w, buf);
    }

    if (s->charge != last_chg) {
        last_chg = s->charge;
        akku_marke(s->charge);         /* laedt / voll / einfach AKKU */
    }

    fmt_mv(buf, s->battery_mv);
    if (!same(buf, last_b)) {
        int end = lcd_text_aa(BATT_WERT_X, ROW_BATT, buf, COL_ITEM,
                              grund_bg(), &font_klein);

        if (end < last_b_end) {
            grund_rect(end, ROW_BATT, last_b_end - 1,
                       ROW_BATT + font_klein.zelle - 1);
        }
        last_b_end = end;
        copy(last_b, buf);
    }
    /* Der Ladestand in Prozent, rechts neben der Spannung.
     *
     * Rechtsbuendig an einer festen Kante: die Zeichenkette ist zwei bis
     * vier Zeichen lang, und eine Zahl, die bei jedem Prozentpunkt
     * seitlich wandert, liest sich schlecht.  In der Akzentfarbe, denn
     * das ist die Zahl, die man wissen will -- die Spannung daneben ist
     * die Herkunft, nicht die Auskunft. */
    fmt_prozent(buf, s->battery_mv);
    if (!same(buf, last_p)) {
        int x0 = BATT_PCT_R - lcd_text_aa_w(buf, &font_klein);

        grund_rect(BATT_WERT_X + 46, ROW_BATT, BATT_PCT_R,
                   ROW_BATT + font_klein.zelle - 1);
        if (buf[0]) {
            lcd_text_aa(x0, ROW_BATT, buf, COL_AKZENT, grund_bg(),
                        &font_klein);
        }
        copy(last_p, buf);
    }
    /* Der Countdown, rechts in derselben Zeile wie der Akku.
     *
     * Er wandert nicht: die Zeichenkette ist mal vier, mal fuenf Zeichen
     * lang, also wird rechtsbuendig gesetzt und das Stueck links davon
     * geloescht, wenn sie kuerzer wird. */
    fmt_standby(buf, s->standby_s);
    if (!same(buf, last_sb)) {
        int x0 = LCD_W - 10 - lcd_text_aa_w(buf, &font_klein);

        if (x0 > last_sb_x) {
            grund_rect(last_sb_x, ROW_BATT, x0 - 1,
                       ROW_BATT + font_klein.zelle - 1);
        }
        if (buf[0]) {
            lcd_text_aa(x0, ROW_BATT, buf, COL_LABEL, grund_bg(),
                        &font_klein);
        }
        last_sb_x = buf[0] ? x0 : LCD_W;
        copy(last_sb, buf);
    }

    {   /* Wechselt das Kabel, muss die STANDBY-Zeile neu gemalt werden.
         * draw_list fasst sonst nur die beiden Zeilen an, zwischen denen
         * die Auswahl wandert -- eine Farbaenderung an einer dritten
         * Zeile kaeme nie auf das Glas.  last_sel = -1 heisst "alles
         * neu", und das kostet einmal eine Liste. */
        int grau = s->charge != 0;

        if (grau != standby_grau) {
            standby_grau = grau;
            last_sel = -1;
        }
    }
    if (s->selected != last_sel) {
        int vorher = last_sel;

        last_sel = s->selected;
        {
            uint8_t ids[UI_ITEM_COUNT];
            int n = ui_main_count(), k;

            for (k = 0; k < n; k++) {
                ids[k] = main_items[ui_main_id(k)];
            }
            draw_list(n, ids, s->selected, ROW_LIST, vorher);
        }
    }
}

/* Title card.
 *
 * The 8x8 font scales by whole pixels and draws its own background, so
 * there is no overlapping or shadowing here -- the look comes from the
 * two red tones, the rules and centred lines.  Widths are 8 * scale per
 * character, which is what the x positions below are built from. */
/* Title card.
 *
 * Scale 4 is the largest the text path draws reliably: at scale 5 whole
 * characters go missing (measured on the panel), so the title is built
 * from 32 px letters.  The font cell is 8 * scale wide, which is where
 * the centred x positions below come from.  lcd_text paints its own
 * background, so nothing overlaps and there is no shadowing. */
/* Zentriert gesetzt -- die Schrift ist proportional, also muss die
 * Breite gemessen werden statt sie aus der Zeichenzahl zu rechnen. */
static int mitte(const char *s, const struct aafont *f)
{
    int w = lcd_text_aa_w(s, f);

    return (LCD_W - w) / 2;
}

/* Das Abschaltbild.
 *
 * Kommt beim Ausschalten aus dem Menue UND bei der Selbstabschaltung,
 * damit man weiss, dass die Waage schlafen geht und nicht leer ist.
 * Abschaltbar in den Einstellungen (ABSCHALTTON). */
void ui_aus_bild(void)
{
    const char *gross = ui_text(T_OFF);
    const char *klein = ui_text(T_AUS_HINWEIS);

    lcd_fill(COL_BG);
    lcd_rect(40, 86, LCD_W - 41, 87, COL_RULE);
    lcd_text_aa(mitte(gross, &font_titel), 100, gross, COL_VALUE, COL_BG,
                &font_titel);
    lcd_text_aa(mitte(klein, &font_klein), 146, klein, COL_AKZENT, COL_BG,
                &font_klein);
    lcd_rect(40, 176, LCD_W - 41, 177, COL_RULE);
    ui_invalidate();
}

/* Das Ladebild von DOOM.
 *
 * Zwischen dem Auswaehlen und dem ersten Spielbild lag bisher nur
 * Schwarz.  Jetzt steht dort, was gleich kommt -- und die Bedienung,
 * die man beim ersten Mal nicht erraet: das Rad dreht, die Taste
 * feuert.  Der Schriftzug ist zweifarbig gesetzt, heller Kern mit
 * dunklerem Schatten einen Punkt versetzt; das gibt ihm Tiefe, ohne
 * dass es eine zweite Schrift braucht. */
void ui_doom_lade(void)
{
    const char *titel = "DOOM";
    const char *hinweis = ui_text(T_DOOM_HINT);
    const char *laedt = ui_text(T_LOADING);
    int x = mitte(titel, &font_titel);

    lcd_fill(COL_BG);

    /* Zwei Balken in Rot, oben und unten, als Rahmen. */
    lcd_rect(0, 56, LCD_W - 1, 59, 0x8000);
    lcd_rect(0, 60, LCD_W - 1, 61, 0x4000);
    lcd_rect(0, 150, LCD_W - 1, 151, 0x4000);
    lcd_rect(0, 152, LCD_W - 1, 155, 0x8000);

    lcd_text_aa(x + 2, 86, titel, 0x6000, COL_BG, &font_titel);   /* Schatten */
    lcd_text_aa(x, 84, titel, 0xFC60, COL_BG, &font_titel);       /* Kern */

    lcd_text_aa(mitte(laedt, &font_klein), 124, laedt, 0xF800, COL_BG,
                &font_klein);
    lcd_text_aa(mitte(hinweis, &font_mini), 170, hinweis, COL_LABEL, COL_BG,
                &font_mini);
    ui_invalidate();
}

void ui_splash(void)
{
    lcd_fill(COL_BG);

    lcd_rect(40, 54, LCD_W - 41, 55, COL_RULE);
    lcd_text_aa(mitte("SCALE", &font_titel), 68, "SCALE", COL_VALUE, COL_BG,
                &font_titel);
    lcd_text_aa(mitte("DOOM", &font_titel), 106, "DOOM", COL_AKZENT, COL_BG,
                &font_titel);
    lcd_rect(40, 150, LCD_W - 41, 151, COL_RULE);
    lcd_text_aa(mitte("by atc1441", &font_klein), 168, "by atc1441",
                COL_LABEL, COL_BG, &font_klein);
    /* Diese Zeile stand in COL_RULE, der Farbe der Trennstriche:
     * (24, 28, 24) auf Schwarz, also praktisch unsichtbar.  Ein Strich
     * darf fast verschwinden, eine Zeile, die sagt, auf welchem Geraet
     * man gerade schaut, nicht. */
    lcd_text_aa(mitte("CK865BLE . HS6621CG . V1.0", &font_mini), 200,
                "CK865BLE . HS6621CG . V1.0", COL_LABEL, COL_BG, &font_mini);
    ui_invalidate();
}


