/* Settings and weighing history in internal flash.
 *
 * One 4 KB sector at 0x004DB000, which link/regions.ld already reserves
 * (SETTINGS) and which the stock firmware does not use -- read back
 * before the first write it was erased, 0xFF throughout.
 *
 * Writing flash while running from flash is the delicate part.  It works
 * here because the ROM's erase and program routines live in the mask
 * ROM, a different memory, so the core fetches instructions from there
 * while the internal flash is busy.  What must not happen is an
 * interrupt in the middle: its handler lives in the flash being erased.
 * So the pair runs with interrupts masked.  An erase takes about a tenth
 * of a second, well inside the watchdog's 32 seconds.
 */
#include "hs6621.h"
#include "store.h"

#define STORE_ADDR  0x000DB000u        /* offset in the internal flash */
#define STORE_MAGIC 0x53434C31u        /* "SCL1" */
#define STORE_VER   5u                 /* 5: doom_ton und drei freie Bytes */

struct page {
    uint32_t magic;
    uint32_t version;
    struct store s;
    uint32_t sum;
};

/* Die Seite, wie sie bis Version 4 aussah.
 *
 * Zwoelf Bytes Kopf, dann der Verlauf.  Version 5 hat vier Bytes mehr
 * (doom_ton und drei freie), hist[] rutscht damit von Offset 12 auf 16
 * und jede Pruefsumme passt nicht mehr -- ohne Uebernahme waere eine
 * geschriebene Seite auf einen Schlag unlesbar und der Verlauf weg.
 * Darum dieser zweite Bauplan: er liest die alte Seite an ihrer Stelle,
 * und store_load() traegt die Felder hinueber.  Beim naechsten Sichern
 * steht sie als Version 5 da. */
struct store_v4 {
    uint8_t  lang, standby_min, sound, n_hist, next_hist, in_game, detail;
    uint8_t  mel_start, mel_aus, farbe, hell, dim_s;
    struct hist_entry hist[STORE_HISTORY];
};

struct page_v4 {
    uint32_t magic;
    uint32_t version;
    struct store_v4 s;
    uint32_t sum;
};

/* Zwei Groessen, die niemand aus Versehen verschieben darf.
 *
 * Solange eine neue Einstellung in die Fuellbyte-Luecke passte, die der
 * Ausrichtung von hist[] wegen ohnehin dastand, blieb das Seitenlayout
 * und mit ihm jede geschriebene Seite lesbar.  Mit doom_ton war die
 * Luecke voll; seitdem gibt es zwei Bauplaene und store_load() traegt
 * die alte Seite in die neue hinueber.  Faellt eine dieser Zahlen um,
 * passt die Uebernahme nicht mehr -- und ein Verlauf, der still
 * verschwindet, ist schlimmer als ein Bau, der stehenbleibt. */
_Static_assert(sizeof(struct store) == 208u, "Seitenlayout verschoben");
_Static_assert(sizeof(struct store_v4) == 204u, "alte Seite nicht mehr lesbar");

static struct store live;

struct store *store(void) { return &live; }

/* Die Stufen des Lichts.
 *
 * Fuenf, und unten eng gesetzt: zwischen 10 und 25 Prozent liegt
 * sichtbar mehr als zwischen 75 und 100, weil das Auge dem Strom nicht
 * linear folgt.  Der Wert ist zugleich das Tastverhaeltnis der PWM --
 * board_backlight() faehrt die Periode auf 100, damit Prozent und
 * Register dasselbe sind (board.c). */
const uint8_t hell_stufen[HELL_STUFEN] = { 10u, 25u, 50u, 75u, 100u };

/* Die Stufen des Dimmens, in Sekunden; die letzte schaltet es ab.
 *
 * Aufsteigend, denn so stehen sie auch auf dem Glas: links der
 * kleinere Wert, rechts der groessere, und "nie" ist der groesste --
 * unendlich lange warten heisst nie dimmen. */
const uint8_t dim_stufen[DIM_STUFEN] = { 10u, 20u, 30u, 60u, (uint8_t)DIM_NIE };

unsigned store_hell(void)
{
    unsigned i;

    for (i = 0; i < HELL_STUFEN; i++) {
        if (live.hell == hell_stufen[i]) {
            return live.hell;
        }
    }
    return HELL_STD;                   /* nie gesetzt oder Unsinn */
}

unsigned store_dim(void)
{
    unsigned i;

    for (i = 0; i < DIM_STUFEN; i++) {
        if (live.dim_s == dim_stufen[i]) {
            return live.dim_s;
        }
    }
    return DIM_STD;                    /* nie gesetzt oder Unsinn */
}

static uint32_t summe(const void *daten, unsigned n)
{
    const uint8_t *p = (const uint8_t *)daten;
    uint32_t v = 0x1234u, i;

    for (i = 0; i < n; i++) {
        v = v * 31u + p[i];
    }
    return v;
}

static uint32_t checksum(const struct store *s)
{
    return summe(s, (unsigned)sizeof *s);
}

static void defaults(void)
{
    unsigned i;

    live.lang = LANG_DE;
    live.standby_min = 2;              /* Minuten bis zum Standby */
    live.farbe = 0;
    live.mel_start = 1;                /* Startmelodie an */
    live.mel_aus = 1;                  /* Abschaltbild und -ton an */
    live.sound = 3;                    /* SND_HIGH: off, quiet, medium, loud */
    live.hell = (uint8_t)HELL_STD;     /* volles Licht */
    live.dim_s = (uint8_t)DIM_STD;     /* nach 20 s zurueckdrehen */
    live.doom_ton = 1;                 /* das Spiel darf laerme */
    live.doom_aus = 0;                 /* und es steht im Menue */
    live.grund = 0;                    /* schwarz hinter der Anzeige */
    live.detail = 0;
    live.in_game = 0;
    live.frei[0] = 0;
    live.n_hist = 0;
    live.next_hist = 0;
    for (i = 0; i < STORE_HISTORY; i++) {
        struct hist_entry *e = &live.hist[i];

        e->grams = e->peak = e->low = 0;
        e->at_s = e->dur_s = 0;
    }
}

void store_load(void)
{
    static union {
        struct page neu;
        struct page_v4 alt;
    } buf __attribute__((aligned(16)));

    rom_flash_dual(SFB_INT_FLASH, 0, STORE_ADDR, (uint8_t *)&buf,
                   (sizeof buf + 15u) & ~15u);
    if (buf.neu.magic == STORE_MAGIC && buf.neu.version == STORE_VER
        && buf.neu.sum == checksum(&buf.neu.s)) {
        live = buf.neu.s;
    } else if (buf.alt.magic == STORE_MAGIC && buf.alt.version == 4u
               && buf.alt.sum == summe(&buf.alt.s, sizeof buf.alt.s)) {
        /* Eine Seite von vorher: Felder hinuebertragen, das Neue auf
         * den Standard.  Der Verlauf kommt mit. */
        const struct store_v4 *a = &buf.alt.s;
        unsigned i;

        defaults();
        live.lang = a->lang;
        live.standby_min = a->standby_min;
        live.sound = a->sound;
        live.n_hist = a->n_hist;
        live.next_hist = a->next_hist;
        live.in_game = a->in_game;
        live.detail = a->detail;
        live.doom_aus = 0;             /* vorher gab es kein Abschalten */
        live.mel_start = a->mel_start;
        live.mel_aus = a->mel_aus;
        live.farbe = a->farbe;
        live.hell = a->hell;
        live.dim_s = a->dim_s;
        for (i = 0; i < STORE_HISTORY; i++) {
            live.hist[i] = a->hist[i];
        }
    } else {
        defaults();
        return;
    }
    if (live.lang >= LANG_COUNT) {
        live.lang = LANG_DE;
    }
    if (live.n_hist > STORE_HISTORY) {
        live.n_hist = 0;
        live.next_hist = 0;
    }
}

int store_save(void)
{
    static struct page buf __attribute__((aligned(16)));
    uint32_t primask;
    unsigned i;

    buf.magic = STORE_MAGIC;
    buf.version = STORE_VER;
    buf.s = live;
    buf.sum = checksum(&buf.s);

    __asm__ volatile("mrs %0, primask\n cpsid i" : "=r"(primask));
    rom_flash_erase4k(SFB_INT_FLASH, 0, STORE_ADDR);
    rom_flash_write(SFB_INT_FLASH, 0, STORE_ADDR, (const uint8_t *)&buf,
                    (sizeof buf + 15u) & ~15u);
    __asm__ volatile("msr primask, %0" : : "r"(primask));

    /* Read it back: a write that did not take is worth knowing about. */
    {
        static struct page check __attribute__((aligned(16)));

        rom_flash_dual(SFB_INT_FLASH, 0, STORE_ADDR, (uint8_t *)&check,
                       (sizeof check + 15u) & ~15u);
        if (check.magic != STORE_MAGIC || check.sum != buf.sum) {
            return -1;
        }
    }
    (void)i;
    return 0;
}

void store_add_weight(const struct hist_entry *e)
{
    live.hist[live.next_hist] = *e;
    live.next_hist = (uint8_t)((live.next_hist + 1u) % STORE_HISTORY);
    if (live.n_hist < STORE_HISTORY) {
        live.n_hist++;
    }
}
