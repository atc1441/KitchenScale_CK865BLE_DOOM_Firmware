/* Platform backend for the CK865BLE scale (HS6621CG).
 *
 * Implements the parts of platform.h that are not display or storage.
 *
 * Input deserves a note.  The scale has a rotary knob and one button, but a
 * port has to be verifiable without somebody standing at the bench pressing
 * things, so buttons come from two places at once: the physical pins and
 * keys injected over SEGGER RTT.  plat_buttons() reports the union, which
 * means a whole play-through can be driven and checked from the host.
 */
#include "scale.h"
#include "lcd.h"
#include "platform.h"
#include "../../fw/scale.h"   /* the load cell, as a trigger */
#include "../../fw/store.h"

void front_menu(void);

/* The core clock.  Not a guess and not 48 MHz, which is what this said
 * until it was checked: the host read the firmware's own millisecond
 * counter twice three seconds apart and got 4,001 ms, so SysTick was
 * ticking at 1,333 Hz against a reload of 48,000 cycles -- 64.0 MHz.
 *
 * It matters beyond the profile.  I_GetTime() is built on plat_ms(), so
 * with 48 MHz here the engine believed a third more time had passed than
 * really had, and ran a third more game tics per real second than DOOM
 * asks for.  Correcting it is both honest timing and less work per frame.
 * .scratch/clk2.py repeats the measurement. */
#ifndef PLAT_HS6621_HZ
#define PLAT_HS6621_HZ 64000000u
#endif

#define SYST_CSR   0xE000E010u
#define SYST_RVR   0xE000E014u
#define SYST_CVR   0xE000E018u

/* The knob and the button -- measured at the bench, not inferred.
 *
 * The earlier guess (29/30/31 by elimination from the boot trace) was
 * wrong, and the pins looked dead because of something else entirely: the
 * stock firmware configures them at 1.75 s of its boot and our trampoline
 * takes over at 0.16 s, so they were never set up at all and simply
 * floated.  board_buttons() now replays that setup.
 *
 * With the pins alive, src/tools/buttons.py watched the input register at
 * 2 kHz while the knob was turned and the button pressed:
 *
 *   turning right  118 steps forward, 2 back, no jumps   (29 detents)
 *   turning left    84 steps back,    2 forward          (20 detents)
 *   pressing        pin 29 goes low, six clean pairs, the knob unmoved
 *
 * So pin 18 and pin 19 are the two phases and pin 29 is the button, held
 * high by its pull and pulled down when pressed.  The pair walks all four
 * states between one detent and the next, which is why a detent is four
 * steps here and not one. */
#define PIN_ENC_A 18
#define PIN_ENC_B 19
#define PIN_KEY   29
#define ENC_PER_DETENT 4
/* Milliseconds a state must hold.  The contacts chatter for a millisecond
 * or two; counting raw edges turned one detent into a dozen steps in both
 * directions until this was added. */
#define ENC_SETTLE 2u
#define KEY_SETTLE 3u
/* The knob is modal: turned on its own it looks left and right, turned
 * with the button held it walks forward and back.  So the button cannot
 * fire the moment it goes down -- it might be about to become a
 * modifier.  It fires on release instead, and only if no detent happened
 * while it was down and the press was short. */
#define KEY_TAP_MS   600u              /* longer than this is not a tap */
#define TAP_GAP_MS   1000u             /* taps this close belong together */
/* Taps in a row that leave the game.
 *
 * Five was too few: a tap is also the fire button, and firing quickly
 * five times in a row dropped the player back into the scale's menu.
 * Ten is still quick to do on purpose and hard to hit by accident.
 *
 * Und die Kette reisst, sobald am Rad gedreht wird.  Zehn Schuesse
 * hintereinander sind im Spiel selten, aber nicht unmoeglich -- im
 * Kampf drueckt man, bis der Gegner liegt.  Wer dabei zielt, dreht; und
 * wer dreht, will offensichtlich weiterspielen und nicht aussteigen.
 * Ohne Drehung zehnmal zu tippen ist dagegen nichts, was im Spiel
 * passiert, sondern genau die Geste, die hinausfuehren soll. */
#define TAPS_TO_MENU 10u
#define KEY_MENU_MS  2000u             /* a hold this long opens the menu */
/* How long a tap holds its key down.
 *
 * Not one tic: at five frames a second the engine is permanently behind
 * and BuildNewTic bails out at "maketic - gametic >= 5" *after* reading
 * the events but *before* building the command.  A press that lives for
 * a single tic falls into that gap -- measured, the fire key reached the
 * resolver seven times and not one ticcmd carried BT_ATTACK.  Holding it
 * for a couple of hundred milliseconds spans several tics, so one of
 * them is bound to be a tic that is actually built. */
#define TAP_HOLD_MS  200u
/* How long one detent holds its key down.
 *
 * This is the feel of walking: the engine moves by a fixed amount per
 * tic, so the distance a detent covers is this time times the tic rate.
 * Detents that follow each other extend the hold, so a continuous turn
 * of the knob walks on continuously instead of stepping.
 *
 * It used to decide the feel of turning as well, and that was wrong --
 * the hold is a length of time and the frame rate decides how many tics
 * fall inside it, so the same flick of the wrist turned seven degrees or
 * thirty-five.  Turning now counts detents instead and is worth a fixed
 * angle each (TURN_PER_DETENT in engine/g_game.c). */
#define ENC_HOLD_MS  150u

static void scan_buttons(void);
__attribute__((noreturn)) void plat_reboot(void);
/* Battery, from the stock firmware's own converter reading (see plat_init).
 *
 * Counts to millivolts: the count is measured, the factor is not.  It
 * assumes a 12-bit converter, a 3.6 V reference and a 1:2 divider, which
 * puts the cell at about 3.5 V -- sensible for a lithium cell in use.  One
 * reading with a meter pins it down; change only BAT_MV_NUM/BAT_MV_DEN. */
#define ADC_BASE            0x400A2000u
#define ADC_RESULT(ch)      (ADC_BASE + 0x70u + (ch) * 4u)
#define ADC_CH_BATTERY      2u
/* Zaehlwerte in Millivolt.
 *
 * Der vorige Faktor 840/401 war an eine einzige Zahl angepasst -- 2005 --
 * und diese Zahl war gar keine Messung, sondern der Blindwert des
 * abgeschalteten Wandlers (board.c, board_battery_raw).  Er ist damit
 * hinfaellig.
 *
 * Der neue Faktor ist GEMESSEN, nicht angenommen: eine Spannungsreihe am
 * Netzteil, sechs Punkte von 4,20 bis 3,70 V (tiefer nicht, darunter
 * faellt der Bordregler und man misst ein anderes Geraet):
 *
 *     4200 mV -> 2712      3900 mV -> 2518
 *     4100 mV -> 2648      3800 mV -> 2451
 *     4000 mV -> 2584      3700 mV -> 2397
 *
 * Die Ausgleichsgerade hat einen Achsenabschnitt von -47 mV, also
 * praktisch null -- der Teiler ist ohmsch, die Gerade geht durch den
 * Ursprung, und der Rest ist Rauschen.  Also ohne Offset:
 *
 *     mV = roh * 1,54816 = roh * 7741 / 5000
 *
 * Damit liegt kein Punkt der Reihe weiter als 10 mV daneben, und das ist
 * die letzte angezeigte Stelle.
 *
 * Der Kanal gibt vorzeichenbehaftet aus; plat_battery_sample nimmt den
 * Betrag, damit ein negativer Ausreisser nicht als Riesenwert
 * durchschlaegt. */
#define BAT_MV_NUM          7741u
#define BAT_MV_DEN          5000u

uint32_t g_battery_raw;

uint32_t plat_battery_mv(void)
{
    return g_battery_raw * BAT_MV_NUM / BAT_MV_DEN;
}

/* Eine frische Messung, geglaettet.
 *
 * Vier Wandlungen und der Mittelwert: der Kanal rauscht um etwa vier
 * Zaehlwerte, das sind 14 mV und damit die letzte angezeigte Stelle.
 * Liefert der Wandler nichts, bleibt der alte Wert stehen -- eine
 * springende Null waere schlechter als ein alter Messwert. */
void plat_battery_sample(void)
{
    uint32_t sum = 0u, n = 0u, i;

    for (i = 0u; i < 4u; i++) {
        int32_t v = (int32_t)(int16_t)board_battery_raw();

        if (v < 0) {
            v = -v;                    /* Sicherung, siehe oben */
        }
        if (v) {
            sum += (uint32_t)v;
            n++;
        }
    }
    if (n) {
        g_battery_raw = sum / n;
    }
}

volatile uint32_t g_wdt_gate = 1;
static volatile uint32_t ms_count;
static volatile uint32_t rtt_held;     /* buttons injected from the host */
static uint32_t phys_state, last_phys;
/* unsigned: EV_PRESS is 0x80, and in a signed byte every press would come
 * back negative -- which callers read as "no event". */
static uint8_t ev_ring[8];
static volatile uint8_t ev_head, ev_tail;
static uint8_t enc_last, enc_cand, enc_hold, key_hold;
static int8_t enc_accum;
static uint8_t key_down, key_turned, tap_count;
static uint32_t key_down_at, tap_last;
static int8_t enc_rel_btn = -1;        /* a detent key still held down */
static uint32_t enc_rel_at;
static int8_t key_rel_btn = -1;        /* a tapped key still held down */
static volatile uint8_t pan_fire;      /* the pan asked for a shot */
static volatile uint8_t quit_req;      /* the taps asked to leave */
static volatile uint32_t last_input_ms; /* for the idle switch-off */
/* The scale's menu counts detents, the game holds keys.
 *
 * One detent only sends a key press when the direction changes -- that
 * is what lets a continuous turn hold the key down and walk on in DOOM.
 * A menu that counts events sees one press for a whole sweep of the
 * knob, which is why scrolling moved a single step however far it was
 * turned.  So the menu switches the knob to counting instead. */
static volatile uint8_t knob_steps_mode;
static volatile int32_t enc_steps;
/* Rastpunkte fuers Drehen im Spiel, seit dem letzten Abholen.
 *
 * Gedreht wurde bisher ueber die Haltezeit der Pfeiltaste (ENC_HOLD_MS),
 * und das war der Grund fuers Ruckeln: bei sechs Bildern in der Sekunde
 * baut die Maschine bis zu fuenf Spieltakte in einem Rutsch, alle
 * innerhalb weniger Mikrosekunden.  Ob die Taste in diesem Rutsch unten
 * war, entschied darum ueber fuenf Takte Drehung oder einen -- gemessen
 * 35 Grad oder 7, bei derselben Handbewegung.
 *
 * Jetzt zaehlt der Rastpunkt selbst.  Die Maschine rechnet ihn in einen
 * festen Winkel um (G_BuildTiccmd), unabhaengig von der Bildrate.  Nur
 * die Rastpunkte ohne gehaltene Taste zaehlen, denn mit Taste laeuft man
 * vor und zurueck statt zu drehen. */
static volatile int32_t turn_steps;
static uint32_t key_rel_at;
/* Counters, read straight out of RAM over SWD: input has to be judged
 * with somebody's hand on the knob, and the tick must not write RTT. */
volatile uint32_t dbg_key_down, dbg_tap, dbg_turn_plain, dbg_turn_mod,
                  dbg_long, dbg_menu;

void delay_loops(uint32_t n)
{
    while (n--) {
        if ((n & 0xFFFFu) == 0u) {
            wdt_kick();
        }
        __asm__ volatile("nop");
    }
}

/* ---- time ---- */

/* ---- sampling profiler ----
 *
 * A frame costs 250 ms and only 50 of them are the display; -Os and -O2 give
 * the same frame rate, which means the time is not where guessing puts it.
 * The debugger cannot answer this (halting this core over SWD fails more
 * often than it works), so the firmware profiles itself: the millisecond
 * tick records the program counter it interrupted.
 *
 * Buckets rather than symbols, because the names live on the host: 256-byte
 * buckets over our own image, 1 KB over the chip's mask ROM -- whose time no
 * compiler flag can shorten, so it has to be visible.
 */
#ifndef PLAT_PROFILE
#define PLAT_PROFILE 1
#endif

#if PLAT_PROFILE
/* Granularity is a RAM budget, not a choice: the level arena wants every
 * byte above the fixed core (link/regions.ld).  512 B still names a
 * function, and the host prints every symbol inside a bucket. */
#define PROF_IMG_N  320u               /* 512 B each: 160 KB of image */
#define PROF_ROM_N  32u                /* 4 KB each: 128 KB of ROM */
#define PROF_ROM_BASE 0x00100000u
#define PROF_OTHER  (PROF_IMG_N + PROF_ROM_N)

static uint16_t prof_hits[PROF_OTHER + 1u];
static uint32_t prof_raw[16];
static uint32_t prof_base, prof_total, prof_rawn, prof_calls;

void prof_sample(uint32_t pc)
{
    uint32_t i;

    if (pc - prof_base < PROF_IMG_N * 512u) {
        i = (pc - prof_base) >> 9;
    } else if (pc - PROF_ROM_BASE < PROF_ROM_N * 4096u) {
        i = PROF_IMG_N + ((pc - PROF_ROM_BASE) >> 12);
    } else {
        i = PROF_OTHER;
    }
    if (prof_hits[i] != 0xFFFFu) {
        prof_hits[i]++;
    }
    /* A 512-byte bucket holds several functions, and when the hottest one
     * matters the names have to be exact.  So every 16th sample keeps its
     * raw address too: sixteen of those pin down what the bucket is. */
    if ((prof_total & 63u) == 0u) {    /* spread over the window */
        prof_raw[prof_rawn++ & 15u] = pc;
    }
    prof_total++;
}

/* Called from the frame profile (lcd_hs6621.c).  Not every second: writing
 * a few hundred buckets as text costs about a fifth of the time it is
 * measuring, which would make the profile a report about itself. */
void prof_dump(void)
{
    char line[160];
    uint32_t i, n = 0, pos;

    if (++prof_calls & 3u) {
        return;
    }
    plat_fmt(line, sizeof line, "psmp base %x total %u",
             (unsigned)prof_base, (unsigned)prof_total);
    rtt_puts(line);
    rtt_puts("\r\n");
    pos = 0;
    for (i = 0; i <= PROF_OTHER; i++) {
        char one[24];

        if (!prof_hits[i]) {
            continue;
        }
        plat_fmt(one, sizeof one, "%u:%u ", (unsigned)i,
                 (unsigned)prof_hits[i]);
        if (pos + 24u > sizeof line) {
            line[pos] = 0;
            rtt_puts("psmp ");
            rtt_puts(line);
            rtt_puts("\r\n");
            pos = 0;
        }
        for (n = 0; one[n]; n++) {
            line[pos++] = one[n];
        }
        prof_hits[i] = 0;
    }
    if (pos) {
        line[pos] = 0;
        rtt_puts("psmp ");
        rtt_puts(line);
        rtt_puts("\r\n");
    }
    pos = 0;
    for (i = 0; i < 16u; i++) {
        char one[12];

        plat_fmt(one, sizeof one, "%x ", (unsigned)prof_raw[i]);
        for (n = 0; one[n]; n++) {
            line[pos++] = one[n];
        }
    }
    line[pos] = 0;
    rtt_puts("praw ");
    rtt_puts(line);
    rtt_puts("\r\n");
    prof_total = 0;
}

/* The tick's real body.  Entered from the naked wrapper below with the
 * interrupted program counter in r0, taken out of the exception frame. */
void SysTick_Body(uint32_t pc);

__attribute__((naked)) void SysTick_Handler(void)
{
    /* The stacked PC is the sixth word of the exception frame.  Returning
     * from SysTick_Body pops the EXC_RETURN this wrapper still holds in lr,
     * which is what leaves the exception. */
    __asm__ volatile("mrs r0, msp\n"
                     "ldr r0, [r0, #24]\n"
                     "b   SysTick_Body\n");
}

void SysTick_Body(uint32_t pc)
{
    prof_sample(pc);
#else
/* Built without the sampler: the frame profile still calls this. */
void prof_dump(void) { }

void SysTick_Handler(void)
{
#endif
    ms_count++;
    if ((ms_count & 0x7Fu) == 0u) {
        g_wdt_gate = 1;                /* open the window, see scale.h */
    }
    wdt_kick();                        /* nothing else feeds it while playing */
    scan_buttons();
    snd_tick();
    /* No RTT writes from here: the buffer is not reentrant, and a write
     * from the tick while the main line is reading keys loses them. */
}

uint32_t plat_ms(void)
{
    return ms_count;
}

void plat_delay_ms(uint32_t ms)
{
    uint32_t t0 = ms_count;

    while (ms_count - t0 < ms) {
        __asm__ volatile("wfi");
    }
}

void plat_idle(void)
{
    void plat_rtt_poll(void);

    plat_rtt_poll();
    __asm__ volatile("wfi");
}

/* The chip answers SWD as a Cortex-M0, but the core is an M4 r0p1 and its
 * DWT is there: a free-running 32-bit cycle counter, which is what any
 * honest measurement of a frame needs.  Enabled in plat_init(); if the unit
 * were missing the counter would simply stay at zero. */
#define DEMCR      0xE000EDFCu
#define DWT_CTRL   0xE0001000u
#define DWT_CYCCNT 0xE0001004u

uint32_t plat_cycles(void)
{
    return REG32(DWT_CYCCNT);
}

static void dwt_init(void)
{
    REG32(DEMCR) |= 1u << 24;          /* TRCENA */
    REG32(DWT_CYCCNT) = 0;
    REG32(DWT_CTRL) |= 1u;             /* CYCCNTENA */
}

/* ---- how fast does code actually run? ----
 *
 * -Os and -O2 give the same frame rate, which no compiler explains: if the
 * renderer were compute bound, better code would show.  The suspicion is
 * that the core stalls fetching instructions out of internal flash.  So
 * measure it: the same loop, once where the linker put it and once copied
 * into SRAM.  The ratio is the answer, and it decides whether moving hot
 * code to RAM is worth its scarce bytes.
 */
static uint32_t bench_body(uint32_t n)
{
    uint32_t i, s = 0;

    /* No calls and no literals, so the copy in RAM is position independent
     * (every constant here is an immediate). */
    for (i = 0; i < n; i++) {
        s += i * 3u;
        s ^= s >> 7;
    }
    return s;
}

static uint32_t bench_ram[32] __attribute__((aligned(8)));
/* volatile, or the compiler drops the call whose result nobody reads -- the
 * first attempt measured "1 cycle" in flash for exactly that reason. */
static volatile uint32_t bench_sink;

static void bench_exec(void)
{
    uint32_t (*in_ram)(uint32_t);
    uint32_t (*in_flash)(uint32_t) = bench_body;
    const uint32_t *src = (const uint32_t *)(uintptr_t)
                          ((uint32_t)(uintptr_t)&bench_body & ~1u);
    uint32_t i, t, flash_cyc, ram_cyc;
    char b[96];

    for (i = 0; i < 32u; i++) {
        bench_ram[i] = src[i];
    }
    in_ram = (uint32_t (*)(uint32_t))(uintptr_t)((uint32_t)(uintptr_t)bench_ram | 1u);

    t = plat_cycles();
    bench_sink = in_flash(20000u);
    flash_cyc = plat_cycles() - t;
    t = plat_cycles();
    bench_sink = in_ram(20000u);
    ram_cyc = plat_cycles() - t;

    plat_fmt(b, sizeof b, "exec 20k loops: flash %u cyc, ram %u cyc (%u%%)",
             (unsigned)flash_cyc, (unsigned)ram_cyc,
             (unsigned)(ram_cyc ? flash_cyc * 100u / ram_cyc : 0u));
    rtt_puts(b);
    rtt_puts("\r\n");
}

/* ---- buttons ---- */

static void push_event(int idx, int press)
{
    uint8_t next = (uint8_t)((ev_head + 1u) & 7u);

    if (next == ev_tail) {
        return;                        /* full: drop, callers can resync */
    }
    ev_ring[ev_head] = (uint8_t)(idx | (press ? EV_PRESS : 0));
    ev_head = next;
    last_input_ms = ms_count;          /* the idle timer starts over */
}

/* Called from the millisecond tick: debounce the pins and turn the knob into
 * left/right presses. */
static void scan_buttons(void);

/* Press a detent's key and keep it down for ENC_HOLD_MS.  Turning on
 * keeps extending that, so a continuous turn is a continuous hold and
 * the player keeps moving instead of stuttering one tic at a time. */
static void enc_press(int b)
{
    if (enc_rel_btn >= 0 && enc_rel_btn != b) {
        push_event(enc_rel_btn, 0);    /* the other way: let it go first */
    }
    if (enc_rel_btn != b) {
        push_event(b, 1);
    }
    enc_rel_btn = (int8_t)b;
    enc_rel_at = ms_count + ENC_HOLD_MS;
}

/* A tap that lasts long enough for the engine to notice it. */
static void key_pulse(int b)
{
    if (key_rel_btn >= 0 && key_rel_btn != b) {
        push_event(key_rel_btn, 0);
    }
    if (key_rel_btn != b) {
        push_event(b, 1);
    }
    key_rel_btn = (int8_t)b;
    key_rel_at = ms_count + TAP_HOLD_MS;
}

static void key_release_due(void)
{
    if (key_rel_btn >= 0 && (int32_t)(ms_count - key_rel_at) >= 0) {
        push_event(key_rel_btn, 0);
        key_rel_btn = -1;
    }
}

/* Die Kette der Antipper, die aus dem Spiel fuehrt (TAPS_TO_MENU).
 *
 * Eine Stelle, von zwei Seiten gerufen: vom Tastendienst unten und von
 * den RTT-Tasten der Bank (rtt_tap).  Die Bank ging bis hierher daran
 * vorbei, der Ausstieg war also nie gepruefter Code -- ausgerechnet der
 * Weg, der versehentlich ausloesen kann. */
static void tap_chain(void)
{
    tap_count = (uint8_t)(ms_count - tap_last < TAP_GAP_MS
                          ? tap_count + 1u : 1u);
    tap_last = ms_count;
    if (tap_count >= TAPS_TO_MENU) {
        tap_count = 0;
        quit_req = 1;                  /* zehn Antipper: zurueck zur Waage */
    }
}

static void enc_release_due(void)
{
    if (enc_rel_btn >= 0 && (int32_t)(ms_count - enc_rel_at) >= 0) {
        push_event(enc_rel_btn, 0);
        enc_rel_btn = -1;
    }
}

static void scan_buttons(void)
{
    /* Grey code: (A, B) = 00, 01, 11, 10 is one way round the ring, and
     * the other way is the other direction.  Indexed by (A << 1) | B. */
    static const uint8_t ring[4] = { 0, 1, 3, 2 };
    uint32_t in = REG32(GPIO_IN);
    uint32_t now = 0;
    unsigned a = (in >> PIN_ENC_A) & 1u, b = (in >> PIN_ENC_B) & 1u;
    unsigned code = ring[(a << 1) | b];
    int i;

    /* Die beiden Statusleitungen des Ladereglers haengen im selben
     * Eingangswort (Pin 30 und 31, board.c).  Sie hier
     * mitzunehmen kostet das Lesen nicht noch einmal und braucht
     * weder Zeitgeber noch zweiten Unterbrecher. */
    board_charge_tick(in);

    /* The button, held for a few ticks before it counts.  A stray press in
     * the scale menu would start the game by itself.
     *
     * It reports as BTN_LIGHT, not BTN_MODE.  The engine maps the six
     * buttons by context (upstream/port/game/i_input.c): in a menu
     * BTN_MODE is the left arrow, which is why the button appeared dead
     * inside DOOM while working in the scale menu.  BTN_LIGHT is ENTER
     * there and FIRE in the game -- the right job for the one button this
     * device has. */
    if (!((in >> PIN_KEY) & 1u)) {     /* active low */
        if (key_hold < KEY_SETTLE) {
            key_hold++;
        }
    } else if (key_hold) {
        key_hold--;
    }
    if (key_hold >= KEY_SETTLE && !key_down) {
        key_down = 1;                  /* note it, but say nothing yet */
        key_down_at = ms_count;
        key_turned = 0;
        dbg_key_down++;
    } else if (key_hold == 0u && key_down) {
        key_down = 0;
        /* Held for a moment, not turned: that is the menu key.
         *
         * Without it the engine cannot be reached at all.  DOOM's menu
         * is opened by BTN_POWER (ctx_key in port/game/i_input.c), and
         * this device has no such button -- so the attract demo ran for
         * ever and swallowed every press, which is why firing appeared
         * dead: the key reached the resolver (dbg_fire) but never a
         * ticcmd (dbg_attack stayed at zero). */
        if (!key_turned && ms_count - key_down_at >= KEY_TAP_MS
            && ms_count - key_down_at < KEY_MENU_MS) {
            key_pulse(BTN_POWER);
            dbg_menu++;
        } else if (!key_turned && ms_count - key_down_at < KEY_TAP_MS) {
            key_pulse(BTN_LIGHT);      /* a tap: fire, and open doors */
            dbg_tap++;
            tap_chain();
        }
    }

    /* One detent of the knob is one press of the matching arrow.  The pair
     * passes all four states between detents, so the steps are summed and
     * only every fourth one is an event -- otherwise a single click would
     * move the selection four places. */
    if (code != enc_cand) {
        enc_cand = (uint8_t)code;
        enc_hold = 0;
    } else if (enc_hold < ENC_SETTLE) {
        if (++enc_hold == ENC_SETTLE) {
            unsigned d = (code - enc_last) & 3u;

            /* Drehrichtung -- hier, an der einzigen Quelle.
             *
             * Aus demselben enc_accum werden zwei Dinge: im Menue
             * Schritte (plat_enc_take), im Spiel Tastendruecke
             * (BTN_VA/BTN_HOLD).  Die Richtung darum NICHT in der
             * Oberflaeche drehen -- dann stimmt nur eines von beiden,
             * und genau das war der Fall: das Menue lief richtig, das
             * Spiel verkehrt herum. */
            if (d == 1u) {
                enc_accum--;
            } else if (d == 3u) {
                enc_accum++;
            }
            enc_last = (uint8_t)code;
            while (enc_accum >= ENC_PER_DETENT) {
                int b = key_down ? BTN_VA : BTN_SAVE;

                enc_accum -= ENC_PER_DETENT;
                key_turned = key_down;
                tap_count = 0;        /* siehe TAPS_TO_MENU */
                if (knob_steps_mode) {
                    enc_steps++;
                } else {
                    enc_press(b);
                    if (!key_down) {
                        turn_steps++;      /* rechtsherum, siehe oben */
                    }
                }
                if (key_down) {
                    dbg_turn_mod++;
                } else {
                    dbg_turn_plain++;
                }
            }
            while (enc_accum <= -ENC_PER_DETENT) {
                int b = key_down ? BTN_HOLD : BTN_MODE;

                enc_accum += ENC_PER_DETENT;
                key_turned = key_down;
                tap_count = 0;        /* siehe TAPS_TO_MENU */
                if (knob_steps_mode) {
                    enc_steps--;
                } else {
                    enc_press(b);
                    if (!key_down) {
                        turn_steps--;      /* linksherum */
                    }
                }
                if (key_down) {
                    dbg_turn_mod++;
                } else {
                    dbg_turn_plain++;
                }
            }
        }
    }

    if (now != last_phys) {
        for (i = 0; i < BTN_COUNT; i++) {
            if ((now ^ last_phys) & BTN_BIT(i)) {
                push_event(i, (now & BTN_BIT(i)) != 0);
            }
        }
        last_phys = now;
    }
    phys_state = now;
    if (pan_fire) {
        pan_fire = 0;
        key_pulse(BTN_LIGHT);          /* the pan, same pulse as the button */
    }
    enc_release_due();
    key_release_due();
}

/* ---- the pan as a trigger ----
 *
 * The scale has a load cell under a flat plate, which is a perfectly
 * good button: press the pan and it fires.  The converter runs at 10 Hz,
 * so a press shows up within a tenth of a second, which is quick enough
 * for a trigger and costs about 100 us of bit-banging when it is read.
 *
 * The resting value drifts with temperature and with whatever is left
 * lying on the pan, so the baseline follows it slowly and only a sharp
 * rise counts.  Hysteresis keeps one press from firing twice.
 */
#define PAN_READ_MS   100u             /* the converter's own rate */
/* A press on the pan, in our counts: 431 per gram.
 *
 * It used to ask for 200 g, which is a firm shove.  Measured on the
 * bench the resting noise is 47 counts over half a minute -- a tenth of
 * a gram -- so the step can be far lighter without false shots, and a
 * normal touch of the pan now fires. */
#define PAN_PRESS     43000            /* ~100 g */
#define PAN_RELEASE   17000            /* ~40 g, so one press fires once */

static uint32_t pan_last;
static int32_t pan_base;
static int pan_down, pan_ready;
volatile uint32_t dbg_pan, dbg_pan_reads, dbg_pan_fail;
volatile int32_t dbg_pan_max, dbg_pan_last;

static void pan_poll(void)
{
    int32_t raw, d;

    if (plat_ms() - pan_last < PAN_READ_MS) {
        return;
    }
    pan_last = plat_ms();
    if (!scale_read_raw(&raw)) {
        dbg_pan_fail++;
        return;
    }
    dbg_pan_reads++;
    if (!pan_ready) {                  /* first reading sets the rest */
        pan_ready = 1;
        pan_base = raw;
        return;
    }
    d = raw - pan_base;
    dbg_pan_last = d;
    if (d > dbg_pan_max) {
        dbg_pan_max = d;               /* the bench reads this to set the step */
    }
    if (!pan_down && d > PAN_PRESS) {
        pan_down = 1;
        dbg_pan++;
        pan_fire = 1;                  /* the tick turns it into a pulse */
    } else if (pan_down && d < PAN_RELEASE) {
        pan_down = 0;
    } else if (!pan_down) {
        pan_base += d / 16;            /* follow the slow drift */
    }
}

/* Leaving the game, from the tick into the main loop.
 *
 * The five taps are counted in the timer interrupt, but the reset is not
 * taken there: the screen still holds the last frame of DOOM, and with
 * the boot and the title card after it that looked like a hang.  So the
 * tick only asks, and the game loop blacks the panel at once -- visible
 * feedback within a frame -- then resets. */
/* Switching off while the game runs.
 *
 *
 * The scale's own menu watches for an idle spell (front.c) but the game
 * loop never returns there, so a forgotten DOOM would have run until the
 * cell was flat.  Same rule and the same ending as in the menu: the
 * settings are written, the panel and the light go off, and the core
 * waits for a press -- which restarts the image. */
static void idle_off_due(void)
{
    void front_power_off(void);        /* front.c, derselbe Weg wie im Menue */
    void panel_set_order(int on);      /* src/fw/lcd.c */
    uint32_t limit = (uint32_t)store()->standby_min * 60000u;

    if (!limit || ms_count - last_input_ms < limit) {
        return;
    }
    /* Am Ladekabel bleibt sie an -- dieselbe Regel wie im Menue
     * (front.c).  Sonst schlaeft ein vergessenes Spiel am Kabel ein und
     * der Laderegler weckt es gleich wieder. */
    if (board_charge) {
        last_input_ms = ms_count;
        return;
    }
    store()->in_game = 0;              /* der naechste Start ist ein voller */

    /* Denselben Weg nehmen wie die Selbstabschaltung im Menue.
     *
     * Hier stand frueher eine eigene, kuerzere Fassung -- Licht aus,
     * panel_sleep, board_power_off.  Ihr fehlte alles, was der Aus-Pfad
     * inzwischen gelernt hat: das panel_wake() davor, damit die
     * Abschaltung aus einem definierten Zustand startet, die Wartezeit,
     * und das Abschaltbild.  Gemessen hing sie bei hellem Licht und
     * hohem Strom fest, statt zu schlafen.  Eine zweite Fassung
     * desselben Ablaufs war von vornherein ein Fehler. */
    /* Vorher auf zeilenweise Adressierung zurueck.
     *
     * Beim Eintritt ins Spiel schaltet front.c auf spaltenweise um
     * (panel_set_order(1)), weil die Spiel-Schleife ihre Punkte so
     * liefert.  Das Abschaltbild zeichnet aber der Treiber der Waage,
     * und der schiebt zeilenweise -- ohne diese Zeile kaeme es verdreht
     * heraus. */
    panel_set_order(0);
    front_power_off();                 /* kehrt nicht zurueck */
    plat_reboot();                     /* nur als Rueckfall */
}

static void quit_due(void)
{
    if (!quit_req) {
        return;
    }
    quit_req = 0;
    lcd_fill(0, 0, PANEL_W - 1, PANEL_H - 1, 0x0000);
    plat_reboot();
}

/* Host keys are picked up wherever the engine looks at input, so a whole
 * session can be driven from the debugger without anybody at the bench. */
void plat_rtt_poll(void);

/* How long the physical button has been down, 0 if it is up.  The
 * button no longer appears in plat_buttons(): the engine must see it as
 * a tap, not as a held key, or every press would fire continuously.
 * Whoever wants the hold -- the scale menu, for switching off -- asks
 * here instead. */
/* Which way the knob behaves: counting for the menu, held keys for the
 * game. */
void plat_knob_steps(int on)
{
    knob_steps_mode = (uint8_t)(on ? 1 : 0);
    enc_steps = 0;
}

/* Detents since the last call, signed.  Taken with interrupts masked --
 * the tick writes it. */
int32_t plat_enc_take(void)
{
    uint32_t primask;
    int32_t v;

    __asm__ volatile("mrs %0, primask\n cpsid i" : "=r"(primask));
    v = enc_steps;
    enc_steps = 0;
    __asm__ volatile("msr primask, %0" : : "r"(primask));
    return v;
}

/* Dasselbe fuer die Rastpunkte des Drehens.  Die Zuweisung ist nicht
 * unteilbar gegen den Millisekundentakt, darum die Unterbrechersperre --
 * sonst geht genau der Rastpunkt verloren, der zwischen Lesen und
 * Nullsetzen faellt. */
int plat_turn_take(void)
{
    uint32_t primask;
    int32_t v;

    __asm__ volatile("mrs %0, primask\n cpsid i" : "=r"(primask));
    v = turn_steps;
    turn_steps = 0;
    __asm__ volatile("msr primask, %0" : : "r"(primask));
    return (int)v;
}

uint32_t plat_key_held_ms(void)
{
    return key_down ? (ms_count - key_down_at) : 0u;
}

uint32_t plat_buttons(void)
{
    uint32_t synth = 0;

    quit_due();
    idle_off_due();
    plat_rtt_poll();
    pan_poll();                        /* the pan fires too */
    /* A detent's key counts as held.
     *
     * II_Tic ends every tic with sync((held & ~late) ^ plat_buttons()),
     * which exists to recover edges a full ring dropped -- but it also
     * undoes anything the engine holds that this function does not
     * report.  The knob's keys are synthetic: they are pushed as events
     * and have no pin of their own, so they were taken back one tic
     * after each detent.  That is why turning and walking moved two or
     * three steps and then stopped however far the knob was turned.
     *
     * Only the detent key is reported here.  A tap (fire, use, menu)
     * stays an event: letting BTN_POWER look held would start the
     * engine's own hold timers. */
    if (enc_rel_btn >= 0) {
        synth = BTN_BIT(enc_rel_btn);
    }
    return phys_state | rtt_held | synth;
}

int plat_event(void)
{
    plat_rtt_poll();
    int v;

    if (ev_head == ev_tail) {
        return -1;
    }
    v = (int)ev_ring[ev_tail];
    ev_tail = (uint8_t)((ev_tail + 1u) & 7u);
    return v;
}

/* Host-side control: 'a'..'f' press a button, 'A'..'F' release it, and a
 * digit taps one.  Called from the engine's idle path. */
void snd_beep(uint32_t hz, uint32_t ms);
void board_wake_on(uint32_t pins);
void board_gpio_set(unsigned pin, unsigned level);
void board_power_off(uint32_t wake_pins);
extern volatile uint32_t board_keep_debug;
extern volatile uint32_t board_sleep_mode;
void board_power_off_ex(uint32_t wake_pins, unsigned stay);
void board_ext_flash_release(void);
void panel_sleep(void);

/* Bench: the off path on a word written over SWD.
 *
 * The RTT keys turned out to be an unreliable trigger -- the up buffer
 * fills while the host is not reading and the firmware then blocks in
 * rtt_puts instead of polling for keys, so a measurement run would
 * silently never reach the sleep.  One word in RAM has none of that.
 * 1: the whole off path, 2: sleep and stay down, 3: sleep with no wake
 * source at all. */
volatile uint32_t board_off_request;

volatile uint8_t plat_schnapp_wunsch;

/* A turn button over RTT is one detent, the same as a click of the knob.
 *
 * Turning no longer rides on the arrow key (see turn_steps), so without
 * this the bench could press the button all it liked and the player
 * would not move -- only the knob in somebody's hand would. */
static void rtt_turn(int b)
{
    if (knob_steps_mode) {
        return;                        /* the scale's own menu counts steps */
    }
    if (b == BTN_SAVE) {
        turn_steps++;
    } else if (b == BTN_MODE) {
        turn_steps--;
    } else {
        return;
    }
    tap_count = 0;                     /* wie am Rad: die Kette reisst */
}

/* Das Loslassen der Taste ueber RTT ist ein Antipper wie am Geraet. */
static void rtt_tap(int b)
{
    if (!knob_steps_mode && b == BTN_LIGHT) {
        tap_chain();
    }
}

void plat_rtt_poll(void)
{
    int c;

    if (board_off_request) {
        uint32_t what = board_off_request;

        board_off_request = 0;
        lcd_backlight(0);
        panel_sleep();
        if (what == 1u) {
            store_save();
            board_power_off(1u << 29);
            plat_reboot();
        } else {
            board_power_off_ex(1u << 29, what == 3u ? 2u : 1u);
        }
    }

    while ((c = rtt_getc()) >= 0) {
        if (c >= 'a' && c < 'a' + BTN_COUNT) {
            rtt_held |= BTN_BIT(c - 'a');
            push_event(c - 'a', 1);
            rtt_turn(c - 'a');
        } else if (c >= 'A' && c < 'A' + BTN_COUNT) {
            rtt_held &= ~BTN_BIT(c - 'A');
            push_event(c - 'A', 0);
            rtt_tap(c - 'A');
        } else if (c >= '0' && c < '0' + BTN_COUNT) {
            push_event(c - '0', 1);
            push_event(c - '0', 0);
            rtt_turn(c - '0');
            rtt_tap(c - '0');
        } else if (c == 'p') {
            /* Bildabzug: hier wird nur der Wunsch vermerkt.
             *
             * Gezeichnet werden muss aus der Schleife heraus, die das
             * Bild kennt -- im Menue front.c, im Spiel die Pumpe --,
             * nicht aus dem Tastendienst. */
            plat_schnapp_wunsch = 1;
        } else if (c == '!') {
            /* Bench: take the off path exactly as the menu's own entry
             * does, from inside the firmware.
             *
             * Driving the user interface over RTT to reach it turned out
             * to be the weak link in every measurement: the scale sits
             * in the weighing screen, where the button toggles the
             * light, and the symbol taken for the menu's selection was
             * not it.  Hours of readings that looked like a sleep
             * regression were a test rig that never reached this call.
             * One key, and there is nothing left to get wrong. */
            /* The light out before the settings: the erase reset the
             * chip while the panel was still drawing (front.c). */
            lcd_backlight(0);
            panel_sleep();
            store_save();
            board_power_off(1u << 29);
            plat_reboot();
        } else if (c == 'R') {
            /* Bench: external flash supply off, no wake. */
            board_sleep_mode = 8u;
            lcd_backlight(0);
            panel_sleep();
            board_power_off_ex(1u << 29, 2u);
        } else if (c == 'Q') {
            /* Bench: flash supply off and pin 2 high, no wake. */
            board_sleep_mode = 8u | 16u;
            lcd_backlight(0);
            panel_sleep();
            board_power_off_ex(1u << 29, 2u);
        } else if (c == 'U') {
            /* Bench: the stock's pull-up field, no wake. */
            board_sleep_mode = 2u;
            lcd_backlight(0);
            panel_sleep();
            board_power_off_ex(1u << 29, 2u);
        } else if (c == 'T') {
            /* Bench: no pull-ups at all, no wake. */
            board_sleep_mode = 4u;
            lcd_backlight(0);
            panel_sleep();
            board_power_off_ex(1u << 29, 2u);
        } else if (c == 'V') {
            /* Bench: the mask ROM's wfi block alone, no wake source. */
            board_sleep_mode = 1u;
            lcd_backlight(0);
            panel_sleep();
            board_power_off_ex(1u << 29, 2u);
        } else if (c == 'W') {
            /* Bench: the mask ROM's wfi block, button wake armed. */
            board_sleep_mode = 1u;
            lcd_backlight(0);
            panel_sleep();
            board_power_off_ex(1u << 29, 1u);
        } else if (c == 'o' || c == 'p' || c == 'q' || c == 'r'
                   || c == 's') {
            /* Bench: build up the sleep variant without a rebuild.
             * o clears it, p adds 1, q adds 8, r adds 64, s adds 512 --
             * every bit of board_power_off_ex's table is reachable. */
            if (c == 'o') {
                board_sleep_mode = 0u;
            } else if (c == 'p') {
                board_sleep_mode += 1u;
            } else if (c == 'q') {
                board_sleep_mode += 8u;
            } else if (c == 'r') {
                board_sleep_mode += 64u;
            } else {
                board_sleep_mode += 512u;
            }
            rtt_printf("sleep mode %u\r\n", (unsigned)board_sleep_mode);
        } else if (c == 'Z') {
            /* Bench: the real off path -- sleep, wake, reboot -- without
             * the settings write, which resets the chip on its own. */
            lcd_backlight(0);
            panel_sleep();
            board_power_off(1u << 29);
            plat_reboot();
        } else if (c == 'Y') {
            /* Bench: sleep with no wake source at all, to measure the
             * depth on its own.  Only cutting the supply comes back. */
            lcd_backlight(0);
            panel_sleep();
            board_power_off_ex(1u << 29, 2u);
        } else if (c == '*') {
            /* Bench: down and stay down.
             *
             * Nothing resets afterwards, so the wake counters in board.c
             * keep their values and the debugger can read them back
             * once it reconnects.  The scale comes up again by cutting
             * the supply. */
            /* No store_save() here: it reset the chip every time, and
             * the SRAM came back with its power-on pattern, so the
             * supply dips under the erase.  What is measured on this
             * path is the sleep, not the settings. */
            rtt_puts("off: backlight\r\n");
            lcd_backlight(0);
            rtt_puts("off: panel\r\n");
            panel_sleep();
            rtt_puts("off: down\r\n");
            board_power_off_ex(1u << 29, 1u);
            rtt_puts("off: back\r\n");
        } else if (c == '$') {
            /* The same path with the debugger left attached: no sleep
             * worth measuring, but a halt still works afterwards. */
            board_keep_debug = 1u;
            /* The light out before the settings: the erase reset the
             * chip while the panel was still drawing (front.c). */
            lcd_backlight(0);
            panel_sleep();
            store_save();
            board_power_off(1u << 29);
            plat_reboot();
        } else if (c == '#') {
            /* Bench: dump the analogue register bank.
             *
             * The chip's regulators live behind 0x0010AF4C, read by
             * index, and 43 uA -- our 88 against the stock's 45 --
             * is the size of a single bit in there.  '#' is outside
             * the letter ranges the button handling swallows. */
            uint32_t (*const areg)(uint32_t) =
                (uint32_t (*)(uint32_t))(0x0010AF4Cu | 1u);
            unsigned i;

            for (i = 0u; i < 16u; i++) {
                rtt_printf("areg %2d = %08x\r\n", (int)i,
                           (unsigned)areg(i));
            }
        } else if (c == '%') {
            /* Bench: run the SDK's clock and sleep-core bring-up,
             * then look again.
             *
             * Analogue register 1 reads 0 here, and rom_deep takes
             * its low 13 bits as the trim for PMU+0x54 -- with zero
             * the retention regulator cannot be set right, which is
             * why its handshake never finished.  0x00104D48 and
             * 0x0010538C are what the stock runs at 0x0043D264. */
            void (*const sysinit)(void) =
                (void (*)(void))(0x00104D48u | 1u);
            void (*const clkinit)(void) =
                (void (*)(void))(0x0010538Cu | 1u);
            uint32_t (*const areg)(uint32_t) =
                (uint32_t (*)(uint32_t))(0x0010AF4Cu | 1u);
            unsigned i;

            sysinit();
            clkinit();
            for (i = 0u; i < 8u; i++) {
                rtt_printf("nach init areg %d = %08x\r\n", (int)i,
                           (unsigned)areg(i));
            }
        } else if (c == 'w') {
            /* Bench: everything the off path switches off, but staying
             * in the menu loop so RTT keeps answering and single
             * consumers can be measured against each other. */
            lcd_backlight(0);
            panel_sleep();
            scale_sleep();
        } else if (c == 'u') {
            board_gpio_set(4, 1);      /* panel supply off (low enables) */
        } else if (c == 'i') {
            board_gpio_set(4, 0);      /* and on again */
        } else if (c == 'j') {
            board_gpio_set(9, 0);      /* converter clock low: it wakes */
        } else if (c == 'k') {
            scale_sleep();             /* clock high: it sleeps */
        } else if (c == 'y') {
            /* Arm the wake pins without sleeping, so the bench can read
             * the PMU back and see that they stuck. */
            board_wake_on((1u << 18) | (1u << 19) | (1u << 29));
        } else if (c == 'z') {
            /* A long note on demand: a 25 ms beep is hard to catch from
             * the host and hard to judge by ear. */
            snd_beep(4000u, 3000u);
        } else if (c >= 'p' && c <= 'w') {
            /* 'p'..'w' set MADCTL 0x00..0xE0 in steps of 0x20.  Which bit
             * pattern puts the picture upright once the panel addresses
             * column by column is a question about this glass, not about
             * the datasheet -- so the camera answers it in one run instead
             * of eight flashes (src/tools/madctl_sweep.py). */
            panel_set_madctl((uint8_t)((uint32_t)(c - 'p') << 5));
        }
    }
}

/* ---- sound ----
 *
 * The scale has a piezo on pin 16, driven by PWM instance 2 (board.c).
 * This is upstream's buzzer backend (upstream/platform/buzzer.c, same
 * licence) with the AT32 timer swapped for that PWM: DMX PC-speaker tone
 * bytes, stepped at 140 Hz out of the millisecond tick by adding 140 to an
 * accumulator and taking a byte whenever it passes 1000.
 *
 * The divider the stock leaves behind gives a 400 kHz counter, so a tone
 * is simply 400000/f counts.  The table is the vanilla PIT divisor table
 * (Chocolate Doom src/i_pcsound.c, Simon Howard, GPL-2.0-or-later)
 * converted to those counts at compile time.
 */
#define TICK_HZ 400000u
#define PIT_HZ  1193181ull

#define P(d) (uint16_t)(((d) * (unsigned long long)TICK_HZ + PIT_HZ / 2) / PIT_HZ)
#define P8(a, b, c, d, e, f, g, h) P(a), P(b), P(c), P(d), P(e), P(f), P(g), P(h)
static const uint16_t snd_period[128] = {
    0,
    P(6818), P(6628), P(6449), P(6279), P(6087), P(5906), P(5736),
    P8(5575, 5423, 5279, 5120, 4971, 4830, 4697, 4554),
    P8(4435, 4307, 4186, 4058, 3950, 3836, 3728, 3615),
    P8(3519, 3418, 3323, 3224, 3131, 3043, 2960, 2875),
    P8(2794, 2711, 2633, 2560, 2485, 2415, 2348, 2281),
    P8(2213, 2153, 2089, 2032, 1975, 1918, 1864, 1810),
    P8(1757, 1709, 1659, 1612, 1565, 1521, 1478, 1435),
    P8(1395, 1355, 1316, 1280, 1242, 1207, 1173, 1140),
    P8(1107, 1075, 1045, 1015, 986, 959, 931, 905),
    P8(879, 854, 829, 806, 783, 760, 739, 718),
    P8(697, 677, 658, 640, 621, 604, 586, 570),
    P8(553, 538, 522, 507, 493, 479, 465, 452),
    P8(439, 427, 415, 403, 391, 380, 369, 359),
    P8(348, 339, 329, 319, 310, 302, 293, 285),
    P8(276, 269, 261, 253, 246, 239, 232, 226),
    P8(219, 213, 207, 201, 195, 190, 184, 179),
};

static uint8_t snd_buf[SND_MAX];
static volatile uint8_t snd_pos, snd_len;
static uint16_t snd_acc;
static uint8_t snd_vol = SND_HIGH;

/* What fraction of the period the piezo is driven for, per volume step.
 * Half the period is as loud as this pad gets; the narrower the pulse,
 * the quieter. */
static const uint8_t snd_duty_div[4] = { 0u, 8u, 4u, 2u };

static uint32_t snd_duty(uint32_t per)
{
    unsigned v = snd_vol < 4u ? snd_vol : 3u;

    return snd_duty_div[v] ? per / snd_duty_div[v] : 0u;
}
static volatile uint32_t snd_nsteps;
static uint32_t snd_hold;              /* ms left of a plain tone */

static void snd_out(uint32_t per, uint32_t duty)
{
    board_tone(per, duty);
}

/* Called from the millisecond tick. */
void snd_tick(void)
{
    uint8_t p, n, t;
    uint32_t per;

    if (snd_hold) {                    /* a plain tone runs on its own */
        if (--snd_hold == 0u) {
            snd_out(0, 0);
        }
        return;
    }
    snd_acc += 140u;
    if (snd_acc < 1000u) {
        return;
    }
    snd_acc -= 1000u;
    snd_nsteps++;
    p = snd_pos;
    n = snd_len;
    if (!n) {
        return;
    }
    if (p >= n) {
        snd_len = 0;
        snd_out(0, 0);
        return;
    }
    t = snd_buf[p];
    snd_pos = (uint8_t)(p + 1u);
    per = t < 128u ? snd_period[t] : 0u;
    if (!per || snd_vol == SND_OFF) {
        snd_out(0, 0);
    } else {
        snd_out(per, snd_duty(per));
    }
}

void snd_play(const uint8_t *tones, uint32_t n)
{
    uint32_t i, primask;

    if (n > SND_MAX) {
        n = SND_MAX;
    }
    __asm__ volatile("mrs %0, primask\n cpsid i" : "=r"(primask));
    snd_len = 0;
    for (i = 0; i < n; i++) {
        snd_buf[i] = tones[i];
    }
    snd_pos = 0;
    snd_hold = 0;
    snd_len = (uint8_t)n;
    __asm__ volatile("msr primask, %0" : : "r"(primask));
}

void snd_stop(void)
{
    uint32_t primask;

    __asm__ volatile("mrs %0, primask\n cpsid i" : "=r"(primask));
    snd_len = 0;
    snd_hold = 0;
    snd_out(0, 0);
    __asm__ volatile("msr primask, %0" : : "r"(primask));
}

bool snd_busy(void) { return snd_len != 0; }

/* Der Ton des Spiels, hart abgeschaltet.
 *
 * Der Weg ueber dmc_set.sound fuehrt ins Leere: front.c setzt ihn,
 * bevor es das Spiel startet, und dmc_boot.c laedt gleich danach die
 * eigenen Einstellungen des Spiels darueber (settings_load in
 * boot_data, sonst set_defaults mit SND_LOW).  Nachgemessen stand
 * dmc_set.sound im laufenden Spiel auf 1, gleich was die Waage sagte --
 * die Zeile war seit jeher wirkungslos.
 *
 * Also eine Stufe tiefer, wo niemand mehr dazwischenkommt: ist die
 * Sperre gesetzt, bleibt die Lautstaerke auf SND_OFF, was auch immer
 * jemand einstellt -- auch das Tonmenue des Spiels selbst.  Sie gilt
 * nur fuer eine Spielsitzung: der Weg zurueck ins Menue startet dieses
 * Abbild neu, und damit steht sie wieder auf null. */
static uint8_t snd_sperre_an;

void snd_volume(int v)
{
    if (snd_sperre_an) {
        v = SND_OFF;
    }
    snd_vol = (uint8_t)v;
    if (v == SND_OFF) {
        snd_stop();
    }
}

void snd_sperre(int an)
{
    snd_sperre_an = (uint8_t)(an != 0);
    if (snd_sperre_an) {
        snd_volume(SND_OFF);
    }
}

void snd_tone(uint32_t hz)
{
    snd_stop();
    if (hz >= 140u && hz <= 20000u && snd_vol != SND_OFF) {
        uint32_t per = TICK_HZ / hz;

        snd_out(per, snd_duty(per));   /* the menu's beeps follow the
                                        * volume setting too */
    }
}

uint32_t snd_steps(void) { return snd_nsteps; }

/* A short note for the scale's own menu: the engine's stepper is not
 * running there, so it is timed by the tick instead. */
void snd_beep(uint32_t hz, uint32_t ms)
{
    snd_tone(hz);
    snd_hold = ms;
}

/* ---- power, settings, faults ---- */

/* Back to the scale's own menu, by restarting this image.
 *
 * Not a system reset: AIRCR SYSRESETREQ does nothing on this chip, which
 * is why five taps used to leave a black screen and never return -- the
 * write went through, the core carried on, and the loop below is where it
 * stayed (measured: ms_count kept counting).  The watchdog is no help
 * either, since the tick feeds it again before its 32 s are up.
 *
 * So the entry point is called again: interrupts off, the tick stopped,
 * every NVIC source disabled and cleared, the stack pointer taken from
 * the vector table, then the reset handler.  That clears .bss, reloads
 * .data and re-runs plat_init, which sets up the panel afresh -- the same
 * state a boot leaves, without the boot ROM in front of it.
 */
__attribute__((noreturn)) void plat_reboot(void)
{
    const uint32_t *vec;
    void (*entry)(void);

    __asm__ volatile("cpsid i" ::: "memory");
    REG32(0xE000E010u) = 0;            /* SysTick off */
    REG32(0xE000E180u) = 0xFFFFFFFFu;  /* no interrupt enabled */
    REG32(0xE000E280u) = 0xFFFFFFFFu;  /* and none pending */
    vec = (const uint32_t *)(uintptr_t)REG32(0xE000ED08u);   /* VTOR */
    entry = (void (*)(void))(uintptr_t)vec[1];
    __asm__ volatile("msr msp, %0" : : "r"(vec[0]));
    __asm__ volatile("cpsie i" ::: "memory");
    entry();
    for (;;) {
    }
}

/* The engine calls this for "Quit Game" (I_Quit), and that should put
 * the scale back the way it was rather than leave a dead screen. */
__attribute__((noreturn)) void plat_power_off(void)
{
    lcd_backlight(0);
    plat_reboot();
}

int settings_load(void *dst, uint32_t size, uint16_t version)
{
    (void)dst; (void)size; (void)version;
    return -1;                         /* always start from the defaults */
}

int settings_save(const void *src, uint32_t size, uint16_t version)
{
    (void)src; (void)size; (void)version;
    return -1;
}

static struct plat_fault fault;
static void (*fault_fn)(void);
static int fault_y;

void plat_fault_get(struct plat_fault *f) { *f = fault; }
void plat_fault_hook(void (*fn)(void)) { fault_fn = fn; }

void plat_fault_line(const char *label, uint32_t value)
{
    char buf[48];

    plat_fmt(buf, sizeof buf, "%s %x", label, value);
    rtt_puts(buf);
    rtt_puts("\r\n");
    if (fault_y < LCD_H - 8) {
        lcd_text(4, fault_y, buf, 0xFFFF, 0x0000, 1);
        fault_y += 10;
    }
}

__attribute__((noreturn)) void plat_panic(const char *msg)
{
    __asm__ volatile("cpsid i");
    fault.msg = msg;
    rtt_puts("PANIC: ");
    rtt_puts(msg);
    rtt_puts("\r\n");
    lcd_fill(0, 0, LCD_W - 1, LCD_H - 1, 0x0000);
    lcd_text(4, 4, "PANIC", 0xF800, 0x0000, 2);
    lcd_text(4, 26, msg, 0xFFFF, 0x0000, 1);
    fault_y = 40;
    if (fault_fn) {
        fault_fn();
    }
    for (;;) {
        wdt_kick();
    }
}

extern uint32_t __stack_bottom[], __stack_top[];

uint32_t plat_stack_used(void)
{
    const uint32_t *p = __stack_bottom;

    while (p < __stack_top && *p == 0xC0DEFACEu) {
        p++;
    }
    return (uint32_t)((const uint8_t *)__stack_top - (const uint8_t *)p);
}

/* ---- bring-up ---- */

/* ---- Fruehstart: den Hochlauf der Stock-Firmware ueberspringen ----
 *
 * Warum: nach dem Wecken laeuft der Kern mit etwa 0,46 MHz statt 64 (im
 * ROM-Verzoegerer 0x001062F4 gemessen).  Der Hochlauf der Stock-Firmware
 * bis zu unserem Haken dauert kalt 0,16 s -- bei diesem Takt also rund
 * 20 Sekunden.  Das sind die 15 s, die zwischen Tastendruck und Bild
 * liegen.  Ihn zu beschleunigen ist bisher nicht gelungen: die
 * Taktaufsetzung 0x001058AC von ganz vorn gerufen aendert nichts, und
 * sys_clk(2) bricht den Boot.  Also ueberspringen wir ihn.
 *
 * Wie wir hierher kommen: der Reset-Einstieg der Stock-Firmware
 * (0x00403054) holt sein Sprungziel aus einem Literal bei 0x0040307C.
 * doomflash.py biegt dieses Wort auf diese Funktion um.  Dass das traegt,
 * ist nachgewiesen -- ein Rumpf an derselben Stelle hat eine Kennung ins
 * RAM geschrieben, und sie stand nach jedem Kaltstart da.
 *
 * Was die Stock-Firmware in diesem Hochlauf tut und wir brauchen: ihr
 * Scatter-Lader legt drei Bloecke ins niedrige RAM -- die
 * Energieverwaltung, die unser Schlaf ruft (0x000004B0, 0x00106A84).
 * Die kopieren wir hier selbst.  Quellen und Laengen wie in board.c.
 *
 * Diese Funktion laeuft, bevor irgendetwas eingerichtet ist: kein .data,
 * kein .bss, nur der Stapel, den das ROM gesetzt hat.  Sie darf darum
 * keine Globalen anfassen und nichts aufrufen, was das tut. */
void early_boot(void);
void Reset_Handler(void);

void early_boot(void)
{
    static const struct { uint32_t von, nach, len; } blk[3] = {
        { 0x00457E34u, 0x00000000u, 0x140u },    /* Vektortabelle */
        { 0x00457F74u, 0x00000140u, 0x1518u },   /* Energieverwaltung */
        { 0x0045948Cu, 0x00001658u, 0x254u },    /* Anhang */
    };
    unsigned i;

    REG32(0x2000E900u) = 0xC0DEF00Du;            /* Kennung: wir waren hier */

    for (i = 0; i < 3u; i++) {
        const volatile uint32_t *q = (const volatile uint32_t *)blk[i].von;
        volatile uint32_t *z = (volatile uint32_t *)blk[i].nach;
        unsigned n = blk[i].len / 4u;

        while (n--) {
            *z++ = *q++;
        }
    }
    /* Momentaufnahme an der fruehesten erreichbaren Stelle.
     *
     * Hier sind wir unmittelbar nach dem ROM-Boot und VOR dem Hochlauf
     * der Stock-Firmware.  Die Momentaufnahme in plat_init zeigt nach
     * einem Tastendruck denselben Taktzustand wie nach einem Kaltstart
     * -- die verlorenen 12 Sekunden liegen also frueher.  Hier teilt
     * sich die Strecke: sind die Register schon in Ordnung, war der
     * ROM-Boot langsam; sind sie anders, richtet der Stock-Hochlauf sie
     * erst noch.
     *
     * Einmalig, wie die andere: der Aus-Pfad loescht die Kennung. */
    /* Die Taktmessung ueber eine 8-Millionen-Schleife ist erledigt und
     * wieder heraus.  Ihr Ergebnis: Kaltstart +2,0 s, Wecken +2,6 s --
     * der Kern laeuft nach dem Wecken also mit vollem Takt, und die 13
     * verlorenen Sekunden waren ein Warten, kein langsames Rechnen.
     * Siehe board_reboot_sleep() in src/fw/board.c. */

    {
        static const uint32_t welche[10] = {
            0x4000100Cu, 0x40001000u, 0x40001050u, 0x40001070u,
            0x400E0000u, 0x400E0010u, 0x400E0024u, 0x400E0064u,
            0x40001004u,   /* CPU_CFG: Bit 2 und Teiler, die der ROM liest */
            0x400E0008u,   /* PMU+0x08: Bit 16 waehlt 64 statt 32 MHz */
        };
        unsigned n;

        if (REG32(0x2000E940u) != 0x5A5AA5A5u) {
            for (n = 0; n < 10u; n++) {
                REG32(0x2000E944u + 4u * n) = REG32(welche[n]);
            }
            REG32(0x2000E940u) = 0x5A5AA5A5u;
        }
    }
    /* und weiter in den Hochlauf der Stock-Firmware, nichts ueberspringen */
    ((void (*)(void))0x00403041u)();
}

/* Haelt early_boot() im Abbild: ohne Verweis wirft der Binder sie weg
   (--gc-sections), und doomflash.py findet sie dann nicht. */
void (* const early_boot_behalten)(void) = early_boot;


/* Momentaufnahme der Takt- und PMU-Register beim Eintritt in
   plat_init -- siehe die Begruendung unten. */
volatile uint32_t dbg_takt_beim_start[8];

void plat_init(void)
{
    /* Taktzustand beim Eintritt festhalten.
     *
     * Ein echter Kaltstart braucht 2,0 s bis zum Bild, ein Weckvorgang
     * 14 -- derselbe ROM-Boot, dieselbe Stock-Firmware, derselbe Code.
     * Der Unterschied kann also nur der Zustand sein, den der Schlaf
     * hinterlaesst.  Diese Momentaufnahme macht ihn vergleichbar:
     * einmal nach einem Kaltstart auslesen, einmal nach einem
     * Tastendruck, und die Abweichung ist die Ursache.
     *
     * Muss ganz vorn stehen -- spaeter hat unser eigener Hochlauf die
     * Register laengst angefasst. */
    {
        static const uint32_t welche[8] = {
            0x4000100Cu, 0x40001000u, 0x40001050u, 0x40001070u,
            0x400E0000u, 0x400E0010u, 0x400E0024u, 0x400E0064u,
        };
        unsigned n;

        /* In unsere Variablen -- die sind nach jedem Start frisch. */
        for (n = 0; n < 8u; n++) {
            dbg_takt_beim_start[n] = REG32(welche[n]);
        }

        /* Und einmalig oberhalb von .bss, wo es einen Reset ueberlebt.
         *
         * Jeder SWD-Verbindungsaufbau setzt den Chip zurueck (am Geraet
         * belegt: die Momentaufnahme stand danach auf null).  Der
         * Zustand nach einem TASTENDRUCK ist darum ueber SWD nicht
         * lesbar -- der Lesezugriff erzeugt vorher einen neuen Hochlauf.
         *
         * Also: der Aus-Pfad loescht die Kennung vor dem Schlafen, der
         * erste Hochlauf danach schreibt die Momentaufnahme, und jeder
         * weitere laesst sie stehen.  So ueberlebt der Druck-Zustand
         * bis zum Auslesen. */
        if (REG32(0x2000E910u) != 0x5A5AA5A5u) {
            for (n = 0; n < 8u; n++) {
                REG32(0x2000E914u + 4u * n) = REG32(welche[n]);
            }
            REG32(0x2000E910u) = 0x5A5AA5A5u;
        }
    }

    /* Haelt early_boot() im Abbild.  Der Binder wirft mit --gc-sections
       alles weg, was niemand erreicht, und doomflash.py braucht das
       Symbol, um das Reset-Literal der Stock-Firmware darauf zu biegen.
       Die Bedingung ist nie wahr -- eine Funktion liegt nicht auf 1. */
    if (early_boot_behalten == (void (*)(void))1u) {
        early_boot();
    }
    /* We arrive from a trampoline inside the stock firmware, so do not
     * assume anything about the interrupt mask it left behind. */
    __asm__ volatile("cpsie i");
    /* Takt hochsetzen, als Erstes.
     *
     * Der Schlaf nimmt den Takt herunter (sys_clk(1), clk_off(3) und
     * osc_off() im Vorlauf von 0x000004B0), und der Weg zurueck ist ein
     * Reset, bei dem niemand ihn wieder hochsetzt -- die PMU- und
     * Taktregister ueberleben den Reset.  Im Loch nach einer Weckung
     * gemessen: ms_count kam in 18 realen Sekunden auf 9,6; der ganze
     * Hochlauf rechnete also mit heruntergefahrenem Takt, und die
     * 2302 ms, die front_ready_ms meldet, waren in Wirklichkeit die 13
     * bis 15 Sekunden zwischen Tastendruck und Bild.
     *
     * 0x001058AC ist die Taktaufsetzung des ROM-Boots selbst:
     *     PMU+0x10 |= 3
     *     0x40001050 = 0
     *     0x4000100C = 8, warten bis es 0 liest
     *     0x4000100C = 1, warten bis Bit 4 steht
     * Dieselbe Folge steht im Rueckkehrweg der Stock-Firmware bei
     * 0x00106A9A: sie holt sich damit nach dem Wecken ihren Takt
     * zurueck.  Genau das tun wir hier. */
    {
        void (*const clock_up)(void) = (void (*)(void))(0x001058ACu | 1u);

        clock_up();
    }
    wdt_kick();
    dwt_init();
#if PLAT_PROFILE
    /* Where our image sits, straight from the vector table pointer we set
     * in _start_c -- no link-time constant to keep in step. */
    prof_base = REG32(0xE000ED08u) & ~0xFFu;
#endif
    rtt_init();
    /* Erst auf den Quarz, dann alles andere.
     *
     * rom_clock_xtal() stand seit Monaten deklariert in hs6621.h und
     * wurde nie gerufen -- diese Firmware lief immer auf dem internen
     * Oszillator.  Im Betrieb merkt man es nicht, der laeuft mit PLL
     * genauso schnell.  Beim Aufwachen aus dem Tiefschlaf aber schon:
     * der ROM-Boot wartet dort 500 ms (0x00100262) und rechnet die in
     * Zyklen bei 32 MHz um, laeuft aber auf dem langsamen Oszillator --
     * aus 500 ms werden 15 Sekunden, in denen die Waage schon wiegt und
     * nur nichts zu sehen ist.  Der laufende Stock hat das
     * Bereitschaftsbit des Quarzes gesetzt (0x4000100C = 0x30 gegen
     * unsere 0x10, dazu 0x40001074 und 0x4000107C auf 1 statt 0) und ist
     * nach 1,4 s da.
     *
     * Nebenbei erklaert das auch, warum mehrere Schreibzugriffe der
     * Takttabelle in board.c nie gegriffen haben: ohne Quarz latchen die
     * Bloecke nicht (siehe hs6621.h). */
    {   /* 0x00105110, siehe hs6621.h -- dieser Uebersetzungseinheit
         * fehlt der Header, also der Zeiger von Hand. */
        void (*const clock_xtal)(void) =
            (void (*)(void))(0x00105110u | 1u);

        clock_xtal();
        }
    /* Und die Taktworte der Stock-Firmware.
     *
     * board_clocks() stand nur im main() der eigenstaendigen Firmware,
     * nicht in diesem Pfad -- dieses Abbild lief also mit fuenf
     * Taktregistern auf anderen Werten als der Stock: 0x4000100C 0x10
     * gegen 0x30, 0x40001040 0xA1 gegen 0x1AE, 0x40001064 3 gegen 0,
     * 0x40001074 und 0x4000107C 0 gegen 1, beide Firmwares im Betrieb
     * nachgemessen.  Im Betrieb merkt man es nicht; der Hochlauf nach
     * dem Tiefschlaf dagegen kriecht, weil der ROM-Boot dort 500 ms in
     * Zyklen abzaehlt und auf dem langsameren Takt sitzt. */
    board_clocks();
    {   /* Analogregister 0, Bits 24 und 25.
         *
         * Im Betrieb traegt die Stock-Firmware dort 0x73C74086, wir
         * 0x70C74086 -- die einzige Abweichung der ganzen Analogbank
         * (areg.py, beide Firmwares im Betrieb gelesen).  Gesetzt wird
         * es ueber die Bank-Routine des ROM; 0x0010B022 setzt Bits. */
        void (*const areg_set)(uint32_t, uint32_t) =
            (void (*)(uint32_t, uint32_t))(0x0010B022u | 1u);

        areg_set(0u, 0x03000000u);
    }
    board_pads();
    board_pinmux();
    board_panel_power();
    board_buttons();
    board_panel_reset();
    /* Hier KEIN Licht.
     *
     * Das Panel haelt sein letztes Bild, solange es Strom hatte -- nach
     * einem VECTRESET also das Bild von vor dem Abschalten.  Ging das
     * Licht vor lcd_init an, blitzte genau dieses alte Bild kurz auf.
     * Eingeschaltet wird erst, wenn etwas Eigenes auf dem Glas steht:
     * unten nach lcd_init wird schwarz gefuellt, und das Licht macht
     * front.c an, sobald das Startbild steht. */

    rtt_puts("\r\nDOOM on the scale\r\n");
    bench_exec();

    REG32(SYST_RVR) = PLAT_HS6621_HZ / 1000u - 1u;
    REG32(SYST_CVR) = 0;
    REG32(SYST_CSR) = 7;               /* core clock, interrupt, enable */

    {   /* Battery.
         *
         * The converter at 0x400A2000 is clocked only while the stock
         * firmware is measuring, and its bring-up lives in a caller chain
         * that is not traced yet -- driving it ourselves just spins.  But
         * the stock measures the battery at about 0.1 s of its boot and we
         * take over at 0.16 s, and the result register still holds that
         * reading: channel 2, averaged over ten samples, the same 2009 the
         * debugger sees at its own breakpoint inside the stock routine.
         *
         * So the value on screen is the stock's own measurement, taken a
         * tenth of a second before this firmware existed.  It is a reading
         * per power-up, not a live one, which for a battery is enough. */
        board_adc_init();
        plat_battery_sample();
        {
            char buf[48];

            plat_fmt(buf, sizeof buf, "battery raw %u -> %u mV",
                     (unsigned)g_battery_raw, (unsigned)plat_battery_mv());
            rtt_puts(buf);
            rtt_puts("\r\n");
        }
    }

    lcd_init(LCD_INIT_DEFAULT);
    rtt_puts("lcd\r\n");
    /* Schwarz, bevor Licht darauf faellt: das Panel traegt noch das
     * Bild von vor dem Abschalten. */
    lcd_fill(0, 0, LCD_W - 1, LCD_H - 1, 0x0000);
#ifdef PLAT_COLOUR_PROBE
    /* Bring-up: paint the whole screen, so the camera can tell our drawing
     * from whatever the stock firmware left on the glass. */
    lcd_fill(0, 0, LCD_W - 1, LCD_H - 1, 0xF800);
    plat_delay_ms(2500);
    lcd_fill(0, 0, LCD_W - 1, LCD_H - 1, 0x07E0);
    plat_delay_ms(2500);
#endif
    /* Out of deep power-down first.
     *
     * The off path leaves the external chip there -- 0xB9, worth about
     * ten microamps of the sleep -- and it answers nothing but 0xAB
     * until it is let out.  board_ext_flash_init() would do it too, but
     * that belongs to the standalone firmware's main(); this image comes
     * up through the stock's boot and never calls it. */
    board_ext_flash_release();
    if (nor_init() != 0) {
        plat_panic("no game flash");
    }
    /* The beeper last.  Bringing PWM instance 2 up before this point made
     * the ROM's flash driver fail its identify -- the panic read "no game
     * flash" -- so it waits until the storage has answered. */
    board_tone_init();
    snd_beep(4000u, 150u);             /* the stock's own 4 kHz, where the piezo is loudest */
    {
        char buf[48];
        plat_fmt(buf, sizeof buf, "nor, stack used %u of %u",
                 (unsigned)plat_stack_used(),
                 (unsigned)((uint8_t *)__stack_top - (uint8_t *)__stack_bottom));
        rtt_puts(buf);
        rtt_puts("\r\n");
    }
}

/* The tick calls this; kept separate so the scan stays out of the header. */
void plat_tick_scan(void)
{
    scan_buttons();
}

int main(void)
{
    plat_init();
    rtt_puts("front\r\n");
    front_menu();                      /* weigh first; DOOM is a menu entry */
    rtt_puts("app_main\r\n");
    app_main();
    plat_power_off();
}

/* Anzeige nach dem Tiefschlaf wieder hochfahren.
 *
 * Der Abschaltweg nimmt dem Panel die Versorgung (Pin 4), gibt seine
 * Leitungen frei und stoppt die Beleuchtungs-PWM.  Nach dem Aufwachen
 * muss genau das zurueck -- und zwar ohne Neustart.  Der Neustart war
 * der Fehler: er fuehrt durch den warmen ROM-Boot, und der wartet dort
 * 16 Millionen Zyklen in dem Glauben, der Kern laufe mit 32 MHz, was er
 * nach dem Schlaf nicht tut (0,46 MHz, am Zyklenzaehler gemessen).  Aus
 * 250 ms werden so 15 Sekunden, in denen die Waage schon wiegt und nur
 * nichts zu sehen ist.  Die Stock-Firmware macht es anders: sie nimmt
 * den Schlaf, der zurueckkehrt, und laeuft weiter -- 1,4 s vom Druck
 * bis zum Bild, nachgemessen. */
void plat_display_resume(void)
{
    board_pads();
    board_pinmux();
    board_panel_power();
    board_buttons();
    board_panel_reset();
    lcd_init(LCD_INIT_DEFAULT);
    /* Erst aufsetzen und schwarz fuellen, dann das Licht -- sonst
     * blitzt das Bild auf, das das Panel noch von vorher traegt. */
    lcd_fill(0, 0, LCD_W - 1, LCD_H - 1, 0x0000);
    board_backlight(store_hell());
    rtt_puts("resume\r\n");
}
