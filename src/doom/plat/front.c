/* The scale's own front end, shown before the game.
 *
 * The point of the whole exercise was not to turn a kitchen scale into a
 * games console but to add to it: it weighs as before, and DOOM is one entry
 * in the list.  So this runs first and only hands over to the engine when
 * the DOOM entry is chosen.
 *
 * Input comes from the knob and the button, and equally from keys injected
 * over RTT (plat_hs6621.c), so the whole path can be exercised from the host.
 */
#include "platform.h"

void rtt_puts(const char *s);
void panel_set_order(int on);   /* src/fw/lcd.c */
void snd_beep(uint32_t hz, uint32_t ms);
void panel_sleep(void);
void panel_wake(void);
void ui_aus_bild(void);
void ui_doom_lade(void);
void board_backlight(unsigned percent);
void board_backlight_level(unsigned percent);
/* Ladeerkennung aus src/fw/board.c: 0 nichts, 1 laedt, 2 voll. */
extern volatile uint8_t board_charge;
void plat_display_resume(void);
static int front_resumed;        /* Aufwachen: Anzeige neu zeichnen */
/* PRUEFHILFE: Millisekunden bis zur Zwangsabschaltung, 0 = aus.
   Sie ruft front_power_off() bei HELLER Anzeige -- also genau den Weg,
   den das Menue nimmt.  Der unterscheidet sich von der
   Selbstabschaltung, bei der die Anzeige schon dunkel ist, und nur der
   Menue-Weg bleibt bei 1,99 mA haengen statt bei 46 uA zu schlafen. */
/* Zwangs-Aus AUS.  Es war ein Testhelfer, und es ist selbst die Ursache
 * der Schleife gewesen, die wie "wacht von alleine auf" aussah: bei 30 s
 * bleibt die Firmware haengen (2,59 mA, flach), ohne den Aus-Pfad je zu
 * betreten -- die Markenspur bei 0x2000E980 blieb null, waehrend die
 * Pruefmarke aus plat_init las --, und der Wachhund setzt nach 13 s
 * zurueck.  Der Weg aus dem Menue dagegen erreicht 0,2 uA und weckt in
 * 0,3 s.  Zum Wiedereinschalten einen Wert in Millisekunden setzen. */
volatile uint32_t front_zwangsaus_ms;
void board_power_off(uint32_t wake_pins);
uint32_t plat_key_held_ms(void);
void plat_reboot(void);
void plat_knob_steps(int on);
int32_t plat_enc_take(void);
uint32_t plat_battery_mv(void);
void plat_battery_sample(void);
extern int detailLevel;        /* port/game/fe_glue.c */
void snd_volume(int vol);
void snd_sperre(int an);   /* der Ton des Spiels, hart aus */
/* Bildabzug: 'p' im RTT-Rueckkanal setzt den Wunsch (plat_hs6621.c),
 * gezeichnet wird er hier, wo das Bild bekannt ist. */
void lcd_schnappschuss(int an);
extern volatile uint8_t plat_schnapp_wunsch;
#include "dmc_fw.h"              /* dmc_set, for the game's own volume */
#include "scale_ui.h"
#include "../../fw/store.h"
#include "../../fw/pics.h"

#define TARE_SPINS 4000u
/* Two quiet minutes, then the light goes out. */
#define FRONT_SLEEP_MS 120000u
/* Hold the button this long to switch off for good. */
#define FRONT_OFF_MS   1500u

/* Wie lange die Waage nach dem Dunkelwerden noch wach bleibt.
 *
 * In diesem Fenster laeuft der Kern weiter und beobachtet die
 * Waegezelle: stellt man in der Zeit etwas auf die Platte, kommt die
 * Anzeige ohne Tastendruck zurueck (weiter unten, beim Gewicht).  Wach
 * sein kostet dabei 11,6 mA -- und es waren einmal dreissig Sekunden.
 * Auf dem Messgeraet sah eine augenscheinlich ausgeschaltete Waage
 * damit aus, als wollte sie nicht schlafen: 89 mA hell, dann 29,7 s
 * lang 11,6 mA, und erst danach 45 uA.  Der Verbrauch war nie das
 * Problem (0,1 mAh gegen 2,2 mAh fuer das Licht davor), das Bild schon.
 * Fuenf Sekunden lassen das Aufwachfenster bestehen und sind auf dem
 * Messschrieb nur noch ein Strich. */
#define FRONT_DUNKEL_MS 5000u
/* Samples averaged for the display; a power of two. */
#define SCALE_HIST     4u
#define SPLASH_MS      1600u   /* how long the title card stays up */

static struct ui_state st = { 0, 0, 1, UI_ITEM_TARE, UI_MAIN };

/* Boundaries of the image, from the linker.  Declared as arrays so the
 * address is the value; none of them is ever read as data. */
extern uint32_t __data_load[], __data_start[], __data_end[];
extern uint32_t __core_end[], __flash_start[], __flash_end[];

/* What the status screen shows.  Gathered here because these are the
 * firmware's own numbers; ui.c only lays them out. */
static void fill_status(struct ui_state *s)
{
    uintptr_t img_end = (uintptr_t)__data_load
                      + ((uintptr_t)__data_end - (uintptr_t)__data_start);

    s->uptime_s = plat_ms() / 1000u;
    s->stack_used = plat_stack_used();
    s->flash_used = (uint32_t)(img_end - (uintptr_t)__flash_start);
    s->flash_free = (uint32_t)((uintptr_t)__flash_end - img_end);
    s->ram_core = (uint32_t)((uintptr_t)__core_end - (uintptr_t)__data_start);
    s->ram_free = (uint32_t)((uintptr_t)__ram_end - (uintptr_t)__core_end);
}
volatile uint32_t front_ready_ms;
static int32_t zero_raw;

static void take_tare(void)
{
    int32_t raw;

    if (scale_read(&raw, TARE_SPINS)) {
        scale_tare(raw);
        zero_raw = raw;
    }
}

/* Off, properly.
 *
 * A long press turns the scale off the way the stock does: the light and
 * the panel first, then the chip itself into the mask ROM's power-down.
 * It is bound to a deliberate hold rather than to the idle timeout --
 * out of that sleep the chip restarts, so it must never happen by
 * surprise while somebody is weighing.
 *
 * The knob and the button are armed as wake sources beforehand, which is
 * what brings it back.  If the ROM declines to sleep, the call simply
 * returns and the menu carries on with the light off. */
/* Zwei kurze Melodien, in den Einstellungen abschaltbar.
 *
 * Der Piezo kann nur einen Ton auf einmal, also sind es Tonfolgen.
 * Seine Resonanz liegt bei etwa 4 kHz (siehe plat_hs6621.c, snd_duty) --
 * darum liegen die Toene in diesem Bereich, sonst hoert man sie kaum.
 * Die Lautstaerke regelt der Nutzer ueber TON; steht die auf aus,
 * schweigen auch die Melodien. */
static void front_tonfolge(const uint16_t *hz, const uint16_t *ms, unsigned n)
{
    unsigned i;

    if (!store()->sound) {
        return;                        /* Ton ganz aus */
    }
    for (i = 0; i < n; i++) {
        snd_beep(hz[i], ms[i]);
        plat_delay_ms(ms[i] + 25u);    /* kurze Luecke zwischen den Toenen */
    }
}

/* Aufsteigend: die Waage ist da. */
void front_startmelodie(void)
{
    static const uint16_t hz[4] = { 2200u, 2900u, 3500u, 4400u };
    static const uint16_t ms[4] = {   90u,   90u,   90u,  160u };

    front_tonfolge(hz, ms, 4u);
}

/* Absteigend: sie geht schlafen. */
void front_ausmelodie(void)
{
    static const uint16_t hz[3] = { 4000u, 3100u, 2200u };
    static const uint16_t ms[3] = {  110u,  110u,  220u };

    front_tonfolge(hz, ms, 3u);
}

void front_power_off(void)
{
    /* The light goes first, then the settings.
     *
     * Erasing the settings sector while the panel and its backlight are
     * still running reset the chip every time -- the SRAM came back with
     * its power-on pattern, so the supply dipped under the erase on top
     * of 89 mA.  With the light already out the same write goes
     * through. */
    /* Das Panel zuerst aufwecken -- aus zwei Gruenden.
     *
     * Erstens muss der Aus-Pfad aus einem definierten Zustand starten.
     * Aus dem Menue heraus ist die Anzeige hell, und dann erreicht er
     * 45 uA.  Bei der Selbstabschaltung hat der Dimm-Zweig weiter unten
     * aber schon board_backlight(0) und panel_sleep() gemacht -- das
     * zweite panel_sleep() hier traf also ein bereits schlafendes
     * Panel, und der Weg blieb bei 10 mA stehen statt zu schlafen.
     * Gemessen und vom Nutzer bestaetigt: Menue-Aus gut, Auto-Aus 10 mA.
     *
     * Zweitens soll die Abschaltmeldung sichtbar sein, und dafuer muss
     * die Anzeige laufen. */
    panel_wake();
    board_backlight(store_hell());
    /* Abschaltbild und Abschaltton -- beides in den Einstellungen unter
     * ABSCHALTTON abschaltbar.  Es kommt bei BEIDEN Wegen: dem
     * Ausschalten im Menue und der Selbstabschaltung, denn gerade bei
     * letzterer soll man sehen, dass die Waage schlafen geht und nicht
     * leer ist. */
    if (store()->mel_aus) {
        ui_aus_bild();
        front_ausmelodie();
        plat_delay_ms(600);
    } else {
        snd_beep(2000u, 200u);
        plat_delay_ms(300);
    }
    board_backlight(0);
    panel_sleep();
    store_save();                      /* settings and history survive */
    /* Der Anzeige Zeit lassen, bevor der Schlaf kommt.
     *
     * Aus dem Menue heraus ist die Anzeige bis zu diesem Moment hell:
     * panel_sleep() schickt dem Panel gerade erst seinen Schlafbefehl,
     * und die PWM des Lichts wird mitten im Takt gestoppt.  Bei der
     * Selbstabschaltung liegt das alles schon Sekunden zurueck -- und
     * nur dieser Weg erreicht die 46 uA, waehrend der Menue-Weg bei
     * 1,99 mA haengen bleibt.  Also 400 ms warten. */
    plat_delay_ms(400);
    /* The button alone wakes it.
     *
     * The stock arms 0xE8000000 -- pins 27, 29, 30 and 31 -- but in our
     * configuration one of those does not rest high, and the chip woke
     * the instant it slept: on the meter that was a tenth percentile of
     * 50 uA against a median of 9 mA, the signature of sleeping, waking,
     * booting and sleeping again.  Pin 29 is the button, measured high
     * at rest, and switching on is all this has to do. */
    /* Everything the stock arms, plus the button's own pin.
     *
     * The stock's PMU reads back 0xC8000000 -- 27, 30 and 31 -- and its
     * button does wake it, so the press reaches one of those; our own
     * reading of pin 29 as "the button" is about where it is read, not
     * where it wakes.  Pin 29 is armed as well: if the pad is not wake
     * capable the bit simply does not stick, which costs nothing. */
    board_power_off(1u << 29);     /* nur die Taste */
    /* Aufgewacht -- und zwar hier, nicht nach einem Neustart.
     *
     * plat_reboot() stand hier, und es hat funktioniert: die Waage
     * kam hoch, wog, meldete ueber RTT.  Nur war sie 15 Sekunden
     * lang dunkel, weil der warme ROM-Boot 16 Millionen Zyklen
     * wartet und der Kern nach dem Schlaf mit 0,46 MHz statt
     * 32 MHz laeuft (am Zyklenzaehler im ROM-Verzoegerer
     * 0x001062F4 gemessen).  Die Stock-Firmware startet deshalb
     * nicht neu: sie nimmt den Schlaf, der zurueckkehrt, und
     * macht weiter -- 1,4 s vom Druck bis zum Bild.  Genau das
     * hier. */
    plat_display_resume();
    front_resumed = 1;
}

/* Wie viele Zeilen das Bild gerade hat.
 *
 * Nicht mehr fest: steht DOOM auf aus, fehlt es im Hauptbild und seine
 * Toneinstellung in den Einstellungen.  Das Rad zaehlt sichtbare
 * Plaetze, nicht Eintraege -- welcher Eintrag an einem Platz steht,
 * sagt ui_main_id() beziehungsweise ui_set_id(). */
static int screen_items(void)
{
    return st.screen == UI_SETTINGS ? ui_set_count()
         : st.screen == UI_HISTORY  ? (store()->n_hist ? store()->n_hist : 1)
         : st.screen == UI_INFO     ? 1
         : st.screen == UI_PICS     ? UI_PIC_COUNT
         : st.screen == UI_GRUND    ? GRUND_STUFEN
         : ui_main_count();
}

/* Returns when the DOOM entry is chosen. */
void front_menu(void)
{
    uint32_t last_draw = 0;
    uint32_t last_act = 0;             /* when something last happened */
    int32_t  last_g = 0;
    int32_t  hist[SCALE_HIST] = { 0 };
    unsigned hist_n = 0;
    int32_t  mean_dg = 0, shown_dg = 0;
    int      w_on = 0;                 /* something is on the pan */
    int      w_ruhig = 0;              /* das Einpendeln ist gemeldet */
    int32_t  w_ruhig_dg = 0;           /* bei welchem Wert gemeldet wurde */
    int32_t  w_peak = 0, w_low = 0;    /* its extremes while it is */
    uint32_t w_start = 0;              /* when it was put down */
    int      was_stable = -1;
    int32_t  pending_w = 0;
    int asleep = 0;

    int warm_start;

    /* Hier noch KEIN Licht.
     *
     * Es muss sein, aber erst, wenn etwas Eigenes auf dem Glas steht.
     * Das Panel haelt sein letztes Bild, solange es Strom hatte, und
     * der Weg zurueck aus dem Aus-Zustand ist ein Neustart, der nur den
     * Kern zuruecksetzt -- ohne diese Reihenfolge blitzte beim Hochlauf
     * kurz das alte Bild auf.  Eingeschaltet wird unten, direkt nach
     * dem Startbild beziehungsweise nach dem ersten Zeichnen.
     *
     * Dass es ueberhaupt hier stehen muss und nicht nur in den Zweigen,
     * die auf Bedienung reagieren: beim Kaltstart leuchtet es ohnehin,
     * weil der Bootlader der Stock-Firmware die PWM laufen laesst, nach
     * dem Aufwachen aber nicht -- der Abschaltweg stoppt sie.  Die
     * Waage kam dadurch hoch und wog auch, nur stockdunkel. */
    store_load();                      /* settings and history from flash */
    /* Coming back out of the game, not starting up: no title card.  The
     * whole return takes about 0.9 s without it and 2.5 s with it, which
     * is what made five taps feel like a hang (measured: 0.26 s before
     * our code runs, 0.6 s of init and tare, 1.6 s of title). */
    snd_volume(store()->sound);        /* the volume the menu was left at */
    warm_start = store()->in_game;
    if (warm_start) {
        store()->in_game = 0;
        store_save();
    }
    scale_init();
    take_tare();
    st.battery_mv = plat_battery_mv();
    if (!warm_start) {
        ui_splash();
        board_backlight(store_hell());          /* jetzt steht etwas da */
        if (store()->mel_start) {
            front_startmelodie();      /* in den Einstellungen abschaltbar */
        }
        plat_delay_ms(SPLASH_MS);
    }
    ui_invalidate();
    ui_draw(&st);
    if (warm_start) {
        board_backlight(store_hell());          /* Rueckkehr aus dem Spiel: ohne
                                        * Startbild, also hier */
    }
    front_ready_ms = plat_ms();        /* bench: how long the way in took */

    plat_knob_steps(1);                /* the menu counts detents */
    for (;;) {
        int ev;
        int32_t steps = plat_enc_take();

        if (plat_schnapp_wunsch) {
            /* Der Bildabzug, aus der Schleife heraus.
             *
             * Alles neu zeichnen, damit auch das auf dem Abzug steht,
             * was schon vor dem Wunsch auf dem Glas stand -- der
             * Mitschnitt kennt nur, was waehrenddessen gemalt wird. */
            plat_schnapp_wunsch = 0;
            lcd_schnappschuss(1);
            ui_invalidate();
            ui_draw(&st);
            lcd_schnappschuss(0);
        }

        if (front_resumed) {        /* gerade aus dem Schlaf zurueck */
            front_resumed = 0;
            asleep = 0;
            last_act = plat_ms();
            was_stable = -1;        /* erzwingt ein Neuzeichnen */
            ui_draw(&st);
        }

        if (steps) {                   /* one entry per detent, however
                                        * fast the knob is turned */
            int n = screen_items();

            last_act = plat_ms();
            if (asleep) {
                asleep = 0;
                panel_wake();
                board_backlight(store_hell());
                ui_invalidate();
            } else {
                st.confirm = 0;
                /* Die Drehrichtung wird in plat_hs6621.c gedreht, an
                 * der Quelle -- hier also wieder schlicht addiert. */
                st.selected = (int)(((st.selected + steps) % n + n) % n);
            }
            ui_draw(&st);
        }
        while ((ev = plat_event()) >= 0) {
            int idx = ev & 7;

            last_act = plat_ms();
            if (asleep) {              /* the first press only wakes it */
                asleep = 0;
                panel_wake();
                board_backlight(store_hell());
                ui_invalidate();
                ui_draw(&st);
                continue;
            }
            if (!(ev & EV_PRESS)) {
                continue;
            }
            {   /* Say what arrived, so the knob and the button can be
                 * checked from the host without watching the display. */
                static const char *const nm[8] = {
                    "HOLD/links", "SAVE", "MODE", "VA/rechts",
                    "LIGHT/Taste", "POWER", "6", "7"
                };
                char b[40];

                if (store()->sound) {
                    snd_beep(4000u, 30u);  /* the piezo at its resonance */
                }
                plat_fmt(b, sizeof b, "btn %s", nm[idx & 7]);
                rtt_puts(b);
                rtt_puts("\r\n");
            }
            /* The knob reports differently depending on whether the
             * button is held (plat_hs6621.c): on its own it gives
             * SAVE/MODE, with the button VA/HOLD.  The menu does not
             * care which way round it was turned, so it takes both. */
            {   /* How many entries the current screen has. */
                int n = screen_items();

                if (idx == BTN_VA || idx == BTN_SAVE) {      /* right */
                    st.confirm = 0;    /* moving away takes the question back */
                    st.selected = (st.selected + 1) % n;
                    ui_draw(&st);
                    continue;
                }
                if (idx == BTN_HOLD || idx == BTN_MODE) {    /* left */
                    st.confirm = 0;
                    st.selected = (st.selected + n - 1) % n;
                    ui_draw(&st);
                    continue;
                }
            }
            if (idx != BTN_LIGHT) {
                continue;
            }
            if (st.screen == UI_HISTORY) {       /* any press returns */
                st.screen = UI_MAIN;
                st.selected = ui_main_platz(UI_ITEM_HIST);
                ui_draw(&st);
                continue;
            }
            if (st.screen == UI_INFO) {
                st.screen = UI_MAIN;
                st.selected = ui_main_platz(UI_ITEM_INFO);
                ui_draw(&st);
                continue;
            }
            if (st.screen == UI_GRUND) {
                /* Die Taste nimmt, was gerade zu sehen ist.
                 *
                 * Gewaehlt wird mit dem Rad, und waehrend man dreht,
                 * liegt das Bild schon da -- die Seite zeigt es so, wie
                 * es spaeter hinter der Anzeige aussieht.  Erst der
                 * Druck schreibt es fest. */
                store()->grund = (uint8_t)st.selected;
                store_save();
                st.screen = UI_SETTINGS;
                st.selected = ui_set_platz(UI_SET_GRUND);
                ui_invalidate();
                ui_draw(&st);
                continue;
            }
            if (st.screen == UI_PICS) {          /* turning pages, a press leaves */
                st.screen = UI_MAIN;
                st.selected = ui_main_platz(UI_ITEM_PICS);
                ui_invalidate();
                ui_draw(&st);
                continue;
            }
            if (st.screen == UI_SETTINGS) {
                struct store *cfg = store();
                int eintrag = ui_set_id(st.selected);

                if (eintrag == UI_SET_CLEAR) {
                    /* Zwei Druecke: der erste fragt, der zweite wirft
                     * den Verlauf weg. */
                    if (!st.confirm) {
                        st.confirm = 1;
                    } else {
                        cfg->n_hist = 0;
                        cfg->next_hist = 0;
                        st.confirm = 0;
                        store_save();
                        if (cfg->sound) {
                            snd_beep(2600u, 120u);
                        }
                    }
                    ui_draw(&st);
                    continue;
                }
                if (eintrag == UI_SET_BACK) {
                    store_save();
                    st.screen = UI_MAIN;
                    st.selected = ui_main_platz(UI_ITEM_SET);
                    ui_invalidate();   /* die Liste kann kuerzer sein */
                    ui_draw(&st);
                    continue;
                }
                /* Alles andere ist eine Leiter.
                 *
                 * Eine Stufe weiter -- und zwar durch dieselbe Ordnung,
                 * die auch die Anzeige liest (ui.c).  Hier stand
                 * frueher je Eintrag die Rechnung, wie es weitergeht,
                 * ein zweites Mal; beim Umsortieren der Liste waere
                 * genau das auseinandergelaufen.  Was bleibt, ist, was
                 * man dabei hoeren oder sehen soll. */
                ui_setting_weiter(eintrag);
                switch (eintrag) {
                case UI_SET_LANG:
                case UI_SET_FARBE:
                    ui_invalidate();   /* jede Beschriftung wechselt */
                    break;
                case UI_SET_HELL:
                    /* Die Stufe ist sofort zu sehen: nur das
                     * Tastverhaeltnis wird gesetzt, die PWM laeuft
                     * weiter -- board_backlight() wuerde sie zum
                     * Umkonfigurieren anhalten, und das blinzelt. */
                    board_backlight_level(store_hell());
                    break;
                case UI_SET_SOUND:
                    /* Aus, leise, mittel, laut -- die Stufe ist gleich
                     * zu hoeren, weil der Piepser des Menues sie
                     * benutzt. */
                    snd_volume(cfg->sound);
                    break;
                case UI_SET_MELODIE:
                    if (cfg->mel_start) {
                        front_startmelodie();   /* gleich vorspielen */
                    }
                    break;
                case UI_SET_ABSCHALT:
                    if (cfg->mel_aus) {
                        front_ausmelodie();
                    }
                    break;
                case UI_SET_GRUND:
                    /* Eigene Seite statt Durchschalten: dort sieht man
                     * das Bild, und auf den Namen kommt es nicht an. */
                    st.screen = UI_GRUND;
                    st.selected = (int)store()->grund;
                    ui_invalidate();
                    break;
                case UI_SET_DOOM:
                    /* Mit DOOM verschwindet auch sein Ton aus der
                     * Liste -- die Auswahl steht auf dem DOOM-Eintrag
                     * und bleibt gueltig, aber gezeichnet werden muss
                     * alles neu. */
                    store_save();
                    ui_invalidate();
                    break;
                case UI_SET_DOOMTON:
                    /* Angeschaltet gibt es einen Ton zu hoeren -- sonst
                     * merkt man erst im Spiel, was man gestellt hat. */
                    if (cfg->doom_ton) {
                        snd_beep(3000u, 60u);
                    }
                    break;
                default:
                    break;
                }
                ui_draw(&st);
                continue;
            }
            {
                /* The physical button reports as BTN_LIGHT (see
                 * plat_hs6621.c); 'c' over RTT still sends BTN_MODE. */
                switch (ui_main_id(st.selected)) {
                case UI_ITEM_TARE:
                    take_tare();
                    st.grams = 0;
                    ui_draw(&st);
                    break;
                case UI_ITEM_SET:
                    st.screen = UI_SETTINGS;
                    st.selected = 0;
                    ui_draw(&st);
                    break;
                case UI_ITEM_HIST:
                    st.screen = UI_HISTORY;
                    st.selected = 0;
                    ui_draw(&st);
                    break;
                case UI_ITEM_INFO:
                    st.screen = UI_INFO;
                    st.selected = 0;
                    fill_status(&st);
                    ui_draw(&st);
                    break;
                case UI_ITEM_PICS:
                    st.screen = UI_PICS;
                    st.selected = 0;
                    ui_invalidate();
                    ui_draw(&st);
                    break;
                case UI_ITEM_OFF:
                    /* Am Kabel ausgegraut und darum wirkungslos --
                     * dieselbe Regel wie bei der Selbstabschaltung. */
                    if (ui_main_tot(UI_ITEM_OFF)) {
                        break;
                    }
                    front_power_off();
                    last_act = plat_ms();
                    asleep = 1;
                    break;
                case UI_ITEM_DOOM:
                    /* Detail 2: 80 Spalten, jede viermal hinaus.  Die
                     * feine Stufe gibt es nicht mehr -- sie kostete ein
                     * Drittel der Bildrate und war die Einstellung
                     * nicht wert. */
                    plat_knob_steps(0);     /* the game holds keys */
                    detailLevel = 2;   /* nur noch grob, siehe r_main.c */
                    /* DOOM TON: darf das Spiel ueberhaupt laerme?
                     *
                     * Getrennt von der Lautstaerke der Waage, weil das
                     * eine eine Vorliebe ist und das andere eine
                     * Ruecksicht: wer den Piepser beim Wiegen hoeren
                     * will, will deshalb noch lange keine Schrotflinte
                     * in der Kueche.
                     *
                     * Hier stand frueher dmc_set.sound = store()->sound
                     * mit dem Vermerk "fe_play nimmt es auf".  Tut es
                     * nicht: dmc_boot.c laedt die eigenen Einstellungen
                     * des Spiels darueber, noch bevor fe_play laeuft.
                     * Darum die Sperre in plat_hs6621.c, unter allem,
                     * was dmc_set noch anfassen koennte.  Ist der Ton
                     * erlaubt, behaelt das Spiel seine eigene
                     * Lautstaerke -- es hat ein Tonmenue dafuer. */
                    snd_sperre(!store()->doom_ton);
                    store()->in_game = 1;   /* the way back skips the title */
                    store_save();
                    ui_doom_lade();   /* statt nur Schwarz */
                    /* From here the panel addresses column by column, the
                     * way the engine hands its pixels over, so a frame
                     * needs one window instead of one per column (see
                     * src/fw/lcd.c).  The scale's own menu above draws
                     * row-major and has had its turn. */
                    panel_set_order(1);
                    return;                      /* hand over to the engine */
                default:
                    break;
                }
            }
        }

        /* So schnell lesen, wie der Wandler liefert.
         *
         * Der CS1237 gibt zehn Messungen je Sekunde, also alle 100 ms.
         * Vorher wurde nur alle 150 ms nachgesehen -- damit ging
         * regelmaessig eine Messung verloren und die Anzeige lief dem
         * Gewicht um bis zu eine halbe Sekunde hinterher.  Jetzt wird
         * alle 30 ms nachgesehen; scale_read_raw kehrt sofort zurueck,
         * wenn nichts bereitsteht, kostet also fast nichts. */
        if (plat_ms() - last_draw > 30u) {
            int32_t raw;

            last_draw = plat_ms();
            if (scale_read_raw(&raw)) {
                int32_t g;

                /* Steadying the reading.
                 *
                 * The cell's own noise is about a tenth of a gram, which
                 * is enough to make a whole-gram display flip back and
                 * forth whenever the true weight sits near a boundary.
                 * Two things stop that: the mean of the last four
                 * samples, and a deadband -- the shown value only moves
                 * once the mean has left it by more than half a gram.
                 * The spread of those four also says whether the reading
                 * has settled, which the display shows by colour. */
                {
                    /* Grosse Aenderung: sofort springen.
                     *
                     * Der Mittelwert ueber vier Messungen beruhigt die
                     * Anzeige im Stand, verzoegert aber jede echte
                     * Aenderung um drei weitere Messungen.  Legt man
                     * etwas auf die Waage, aendert sich der Wert um
                     * Gramm, waehrend das Rauschen der Zelle bei einem
                     * Zehntel liegt -- die beiden lassen sich also
                     * sauber trennen.  Bei mehr als drei Gramm Sprung
                     * wird der Verlauf mit dem neuen Wert gefuellt:
                     * die Anzeige folgt dann der naechsten Messung
                     * statt der uebernaechsten. */
                    int32_t neu = scale_decigrams(raw);
                    int32_t d = neu - mean_dg;

                    if (hist_n >= SCALE_HIST && (d > 30 || d < -30)) {
                        unsigned k;

                        for (k = 0; k < SCALE_HIST; k++) {
                            hist[k] = neu;
                        }
                        shown_dg = neu;
                        /* Und die Ruhe muss neu erarbeitet werden.
                         *
                         * Die Fuellung oben setzt vier gleiche Werte in
                         * den Verlauf -- deren Spanne ist null, der Wert
                         * gilt also sofort als eingependelt, obwohl er
                         * gerade erst gesprungen ist.  Genau daran kam
                         * der Einpendel-Ton zu frueh, noch bevor sich
                         * die Waage ueberhaupt beruhigt hatte.  Der
                         * Zaehler zurueck auf null heisst: erst wieder
                         * vier ECHTE Messungen, und die muessen auch
                         * zusammenpassen. */
                        hist_n = 0;
                    }
                }
                hist[hist_n++ & (SCALE_HIST - 1u)] = scale_decigrams(raw);
                {
                    int32_t sum = 0, lo = hist[0], hi = hist[0];
                    unsigned k;

                    for (k = 0; k < SCALE_HIST; k++) {
                        int32_t v = hist[k];

                        sum += v;
                        if (v < lo) {
                            lo = v;
                        }
                        if (v > hi) {
                            hi = v;
                        }
                    }
                    mean_dg = sum / (int32_t)SCALE_HIST;
                    st.stable = (hist_n >= SCALE_HIST) && (hi - lo <= 3);
                }
                if (mean_dg - shown_dg > 5 || shown_dg - mean_dg > 5) {
                    shown_dg = mean_dg;
                }
                g = (shown_dg + (shown_dg < 0 ? -5 : 5)) / 10;

                if (st.screen == UI_INFO && !asleep) {
                    static uint32_t last_info;   /* the uptime has to tick */

                    if (plat_ms() - last_info >= 1000u) {
                        last_info = plat_ms();
                        fill_status(&st);
                        ui_draw(&st);
                    }
                }
                if (g != st.grams || st.stable != was_stable) {
                    st.grams = g;
                    was_stable = st.stable;
                    if (!asleep) {
                        ui_draw(&st);
                    }
                }
                /* A weighing is done when the pan is empty again: the
                 * last settled value above five grams is what gets
                 * remembered, one entry per thing weighed rather than
                 * one per reading.
                 *
                 * While something is on the pan the extremes and the
                 * time are collected as well, so the entry says more
                 * afterwards than a single number: what the scale saw at
                 * its highest and lowest, how long the thing lay there,
                 * and at what point of this session. */
                if (g >= 5) {
                    if (!w_on) {
                        w_on = 1;
                        w_start = plat_ms();
                        w_ruhig = 0;
                        /* Kurzer Piep beim AUFLEGEN.
                         *
                         * Ab hier zaehlt die Waage das Stueck als
                         * Wiegung mit -- Hoechst- und Tiefstwert, Dauer
                         * -- und beim Abnehmen wird der Wert
                         * festgehalten (der zweite, hoehere Piep).  Ohne
                         * dieses Zeichen weiss man nicht, ab wann es
                         * zaehlt. */
                        if (store()->sound) {
                            snd_beep(2600u, 30u);
                        }
                        w_peak = w_low = g;
                    }
                    if (w_ruhig
                        && (mean_dg - w_ruhig_dg > 10
                            || w_ruhig_dg - mean_dg > 10)) {
                        w_ruhig = 0;   /* ueber ein Gramm bewegt: neu melden */
                    }
                    if (g > w_peak) {
                        w_peak = g;
                    }
                    if (g < w_low) {
                        w_low = g;
                    }
                    if (st.stable) {
                        /* Zweiter Piep: der Wert steht.
                         *
                         * Drei Toene erzaehlen den Vorgang -- 2600 Hz
                         * beim Auflegen, 3000 wenn der Wert eingependelt
                         * ist, 3400 beim Abnehmen, wenn er in den
                         * Verlauf geht.  Der mittlere kann ausbleiben:
                         * kommt etwas nie zur Ruhe, gibt es nichts zu
                         * melden.
                         *
                         * Er kann MEHRMALS kommen: aendert man das
                         * Gewicht noch einmal -- nachlegen, abnehmen --,
                         * pendelt es sich erneut ein, und das ist wieder
                         * eine Meldung wert.  Dafuer merkt w_ruhig_dg,
                         * bei welchem Wert zuletzt gemeldet wurde; mehr
                         * als ein Gramm Unterschied gibt den Ton wieder
                         * frei.  Rauschen von einem Zehntel Gramm tut
                         * das nicht, es piept also nicht in einem fort. */
                        if (!w_ruhig) {
                            w_ruhig = 1;
                            w_ruhig_dg = mean_dg;
                            if (store()->sound) {
                                snd_beep(3000u, 35u);
                            }
                        }
                        pending_w = g;
                    }
                } else if (g < 2) {
                    if (w_on && pending_w) {
                        struct hist_entry e;

                        e.grams = pending_w;
                        e.peak = w_peak;
                        e.low = w_low;
                        e.at_s = (uint16_t)(plat_ms() / 1000u);
                        e.dur_s = (uint16_t)((plat_ms() - w_start) / 1000u);
                        store_add_weight(&e);
                        if (store()->sound) {
                            snd_beep(3400u, 40u);
                        }
                    }
                    w_on = 0;
                    w_ruhig = 0;
                    pending_w = 0;
                }
                if (g - last_g > 2 || last_g - g > 2) {
                    last_g = g;        /* a real change, not drift */
                    last_act = plat_ms();
                    if (asleep) {
                        asleep = 0;
                        panel_wake();
                        board_backlight(store_hell());
                        ui_invalidate();
                        ui_draw(&st);
                    }
                }
                {   /* The raw count on RTT once a second: the factor from
                     * counts to grams is a guess until somebody puts a
                     * known weight on the pan, and this is how that one
                     * measurement gets back to the host. */
                    static uint32_t last_say;

                    if (plat_ms() - last_say > 1000u) {
                        char b[64];

                        last_say = plat_ms();
                        plat_fmt(b, sizeof b,
                                 "scale raw %d zero %d delta %d -> %d.%d g",
                                 (int)raw, (int)zero_raw,
                                 (int)(raw - zero_raw),
                                 (int)(scale_decigrams(raw) / 10),
                                 (int)(scale_decigrams(raw) % 10 < 0
                                       ? -(scale_decigrams(raw) % 10)
                                       : scale_decigrams(raw) % 10));
                        rtt_puts(b);
                        rtt_puts("\r\n");
                    }
                }
            }
        }
        /* Going to sleep.
         *
         * A kitchen scale spends nearly all its life untouched, so the
         * backlight is what empties the cell: it is the only part here
         * that draws tens of milliamps.  After two quiet minutes the
         * light goes out and the panel is put into its own sleep (0x28
         * and 0x10, see src/fw/lcd.c); the core then idles in wfi, woken
         * by the millisecond tick, which is also what keeps watching the
         * knob and the button.
         *
         * Weight counts as activity: something being put on the pan
         * should keep the scale awake, the same as a key. */
#ifdef BENCH_AUTO_OFF
        /* Bench build only: switch off by itself, so the sleep current
         * can be measured with no debugger attached at all -- the probe
         * drives its lines into the sleeping chip and costs milliamps. */
        if (plat_ms() > BENCH_AUTO_OFF * 1000u) {
            front_power_off();
            last_act = plat_ms();
            asleep = 1;
        }
#endif
        {   /* Hold the button to switch off.
             *
             * Not before it has been let go once.  Switching on means
             * pressing, and a press is easily held for longer than the
             * boot takes -- the scale came up, saw the button still
             * down, counted to FRONT_OFF_MS and switched off again.
             * From the outside that looks exactly like a device that
             * will not turn on. */
            static int off_armed;

            if (!off_armed) {
                if (!plat_key_held_ms()) {
                    off_armed = 1;
                }
            } else if (plat_key_held_ms() > FRONT_OFF_MS) {
                front_power_off();
                last_act = plat_ms();
                asleep = 1;            /* dark either way */
            }
        }
        /* Die verbleibende Zeit bis zum Standby, fuer die Anzeige.
         *
         * Der Countdown zaehlt auf das AUS, denn das ist, was man
         * wissen will -- dunkel wird es FRONT_DUNKEL_MS davor, die
         * Anzeige verschwindet also bei 5.  Jede echte Gewichtsaenderung setzt
         * last_act neu, ein Wiegen laesst die Zeit also von vorn
         * beginnen.  Ohne eingestellte Zeit: -1, dann zeigt die Anzeige
         * nichts. */
        {
            static int32_t gezeigt = -2;
            int32_t rest = -1;

            if (store()->standby_min && !board_charge) {
                uint32_t bis = (uint32_t)store()->standby_min * 60000u;
                uint32_t her = plat_ms() - last_act;

                rest = (her >= bis) ? 0 : (int32_t)((bis - her + 999u) / 1000u);
            }
            st.standby_s = rest;
            if (rest != gezeigt) {     /* einmal je Sekunde, nicht oefter */
                gezeigt = rest;
                if (!asleep && st.screen == UI_MAIN) {
                    ui_draw(&st);
                }
            }
        }
        /* Der Ladezustand, aus derselben Schleife.
         *
         * board_charge entsteht im Takt (board.c) und ist schon
         * entprellt; hier wird nur noch gemeldet, wenn er sich geaendert
         * hat.
         *
         * Am Kabel ist es sehr wohl ein Betriebszustand -- das stand
         * hier lange anders.  Gemeldet war: waehrend des Ladens lief die
         * Standby-Zeit ab, die Waage schlief ein und ging nach etwa
         * fuenfzehn Sekunden von selbst wieder an.
         *
         * Woran das Aufwachen genau lag, ist NICHT nachgemessen.  Nahe
         * liegt der armierte Weckpin-Satz: board_wake_on legt 0xC8000000
         * zurueck, und das sind die Pins 27, 30 und 31 -- 30 und 31 sind
         * die beiden Statusleitungen des Ladereglers.  Am Kabel wechseln
         * die aber, sobald der Regler zwischen "laedt" und "voll"
         * umschaltet.  Dass der Satz Pflicht ist und nicht Zierde, steht
         * in board.c: ohne ihn schlaeft der Chip gar nicht erst ein.
         *
         * Statt am Weckgrund zu drehen -- und damit an dem einen Satz,
         * der die 45 uA ueberhaupt erst erreicht -- ist die Regel jetzt
         * die einfache: am Kabel wird nicht abgeschaltet.  Damit kommt
         * die Lage nicht mehr vor, und die Ursache darf ungeklaert
         * bleiben.  Strom zu sparen, waehrend Strom hineinfliesst,
         * ergibt ohnehin keinen Sinn.  Dasselbe gilt im Spiel
         * (idle_off_due in plat_hs6621.c).  Gedimmt wird weiter nach
         * DIMMEN NACH -- "an bleiben" heisst ablesbar bleiben, nicht
         * stundenlang mit vollen 89 mA leuchten. */
        {
            static int gemeldet = -1;
            static uint32_t akku_zeit;

            /* Die Spannung, einmal je Sekunde statt einmal je Leben.
             *
             * Vorher stand sie genau einmal da, beim Hochlauf, und auch
             * das war keine Messung (plat_hs6621.c).  Jetzt wird sie
             * wirklich gewandelt -- vier Wandlungen dauern zusammen
             * weniger als eine Millisekunde, das Wiegen laeuft mit 30 ms
             * und merkt davon nichts. */
            if (plat_ms() - akku_zeit >= 1000u) {
                uint32_t vorher = st.battery_mv;

                akku_zeit = plat_ms();
                plat_battery_sample();
                st.battery_mv = plat_battery_mv();
                /* Ohne eingestellte Standby-Zeit laeuft kein Countdown,
                 * also zeichnet den auch niemand neu -- die Spannung
                 * braucht darum ihren eigenen Anstoss. */
                if (st.battery_mv != vorher && !asleep
                    && st.screen == UI_MAIN) {
                    ui_draw(&st);
                }
            }

            st.charge = (int)board_charge;
            if (st.charge != gemeldet) {
                int war = gemeldet;

                gemeldet = st.charge;
                /* Jede Aenderung am Kabel setzt die Uhr neu.
                 *
                 * Beim Anstecken, weil hinschaut, wer ansteckt -- eine
                 * schlafende Waage kommt dafuer auch zurueck.  Vor allem
                 * aber beim ABziehen: waehrend des Ladens laeuft keine
                 * Standby-Zeit, last_act ist nach einer Nacht am Kabel
                 * also uralt, und ohne diese Zeile faellt die Waage in
                 * derselben Sekunde ins Standby, in der man das Kabel
                 * zieht. */
                last_act = plat_ms();
                if (st.charge && !war && asleep) {
                    asleep = 0;
                    panel_wake();
                    board_backlight(store_hell());
                    ui_invalidate();
                }
                if (!asleep && st.screen == UI_MAIN) {
                    ui_draw(&st);
                }
            }
        }
        /* Sparlicht: nach einer Weile ohne alles wird es dunkler.
         *
         * Zwischen hell und dunkel fehlte eine Stufe.  Wer etwas auf
         * die Platte legt, schaut die ersten Sekunden hin und danach
         * nicht mehr -- das Licht brannte aber mit vollen 89 mA weiter,
         * bis die Standby-Zeit um war.  Jetzt geht es nach der unter
         * DIMMEN NACH eingestellten Zeit ohne Taste, Rad und
         * Gewichtsaenderung auf ein Drittel zurueck, und die erste
         * Bewegung holt es wieder.
         *
         * Ein Drittel und nicht aus: man soll noch ablesen koennen, was
         * auf der Waage liegt.  Die Untergrenze von 5 Prozent ist fuer
         * den, der schon auf 10 Prozent steht -- ein Drittel davon
         * waere nichts mehr.
         *
         * last_act ist dasselbe, woran auch das Abdunkeln und die
         * Selbstabschaltung haengen: eine echte Gewichtsaenderung zaehlt
         * als Bedienung, ein Zappeln von zwei Gramm nicht. */
        {
            static unsigned licht_ist = 0xFFFFu;

            if (asleep) {
                licht_ist = 0xFFFFu;   /* beim Aufwachen neu setzen */
            } else {
                unsigned soll = store_hell();
                unsigned dim = store_dim();

                if (dim != DIM_NIE
                    && plat_ms() - last_act > dim * 1000u) {
                    soll = soll / 3u;
                    if (soll < 5u) {
                        soll = 5u;
                    }
                }
                if (soll != licht_ist) {
                    licht_ist = soll;
                    board_backlight_level(soll);
                }
            }
        }
        /* Die eingestellte Zeit ist die Zeit bis zum STANDBY.
         *
         * Dunkel wird es FRONT_DUNKEL_MS vorher -- frueher lag es
         * andersherum, die Anzeige ging nach der eingestellten Zeit aus
         * und die Waage erst dreissig Sekunden spaeter.  Damit lief sie
         * immer eine halbe Minute laenger, als eingestellt war.  Jetzt
         * bedeutet "1 MIN" wirklich eine Minute, und der Spielpfad
         * (idle_off_due in plat_hs6621.c) rechnet schon immer so. */
        if (!asleep && store()->standby_min && !board_charge) {
            uint32_t bis = (uint32_t)store()->standby_min * 60000u;
            uint32_t dunkel = (bis > FRONT_DUNKEL_MS)
                            ? bis - FRONT_DUNKEL_MS : bis / 2u;

            if (plat_ms() - last_act > dunkel) {
                asleep = 1;
                board_backlight(0);
                panel_sleep();
            }
        }
        /* Und dann aus, genau zur eingestellten Zeit.
         *
         * Dimmen allein kostet noch etwa 18 mA -- Kern, Anzeigetreiber
         * und Wandler laufen weiter --, waehrend der Aus-Weg 45 uA
         * erreicht.  Eine auf der Arbeitsplatte vergessene Waage haette
         * ihre Zelle sonst an einem Tag leer.  Die Taste holt sie
         * zurueck. */
        if (front_zwangsaus_ms && plat_ms() > front_zwangsaus_ms) {
            front_zwangsaus_ms = 0;
            front_power_off();
            last_act = plat_ms();
        }
        if (asleep && store()->standby_min && !board_charge
            && plat_ms() - last_act
               > (uint32_t)store()->standby_min * 60000u) {
            front_power_off();
            last_act = plat_ms();
        }
        plat_idle();
    }
}
