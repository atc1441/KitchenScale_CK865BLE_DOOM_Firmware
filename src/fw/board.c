/* Board bring-up for the CK865BLE: pin multiplexer and the external-flash
 * SFB instance.
 *
 * The boot ROM leaves every pin on its default function (0x1C), so a
 * standalone firmware has to restore the board's wiring itself.  These values
 * were read out of the running stock firmware over SWD -- the pin numbers and
 * function codes are exactly what it had programmed.
 */
#include "hs6621.h"
#include "scale.h"

/* Vorerst gesetzt: der Tiefschlaf wird vermessen. */
#define BOARD_ROM_SLEEP 1

uint32_t g_clock_wait, g_clock_ready;

/* Pin function per pin, index = pin number. 0x1C is "unused".
 * 0x48..0x4D are the six external-flash QSPI signals on pins 20..25. */
static const uint8_t pin_func[32] = {
    /*  0 */ 0x00, 0x00, 0x1C, 0x1C,
    /*  4 */ 0x1C, 0x0C, 0x0B, 0x1C,
    /*  8 */ 0x00, 0x1C, 0x1C, 0x1F,
    /* 12 */ 0x21, 0x20, 0x19, 0x1C,
    /* 16 */ 0x2F, 0x1C, 0x1C, 0x1C,
    /* 20 */ 0x4A, 0x4D, 0x49, 0x4B,
    /* 24 */ 0x4C, 0x48, 0x1C, 0x1C,
    /* 28 */ 0x1C, 0x1C, 0x1C, 0x1C,
};

/* SFB register image of the external flash (quad, 64 MHz) as the stock
 * firmware configures it. +0x20 is a DMA buffer pointer and is left alone. */
static const struct { uint8_t off; uint32_t val; } ext_sfb_regs[] = {
    { 0x0C, 0x009E0500 },
    { 0x10, 0x6B32E645 },   /* 0x6B quad read, 0x32 quad program */
    { 0x18, 0xFF03FF00 },
    { 0x24, 0x00003B3B },   /* 0x3B dual read */
    { 0x28, 0x00005402 },
    { 0x2C, 0x02050200 },   /* 0x02 page program, 0x05 read status */
    { 0x30, 0x00000004 },
    { 0x34, 0x02050200 },
    { 0x3C, 0x00000003 },
    { 0x40, 0x00000008 },
    { 0x4C, 0x40000000 },
};

/* Clock control words the stock firmware's main() ends up with.  Chain-loaded
 * we start before that, so several peripherals -- the DMA the LCD transfers
 * depend on among them -- are still gated.  Bit 0 set means "disabled" in
 * these registers, which is why the PWM and DMA blocks read back as zero
 * until this runs. */
static const struct { uint32_t addr; uint32_t val; } clocks[] = {
    { 0x40001008, 0x00000008 },
    { 0x4000100C, 0x00000030 },
    { 0x40001018, 0x00000000 },   /* backlight PWM */
    { 0x4000101C, 0x00000000 },
    { 0x40001020, 0x2A006806 },
    { 0x40001040, 0x000001AE },
    { 0x40001058, 0x00000000 },
    { 0x40001064, 0x00000000 },
    { 0x40001070, 0x0001E03B },
    { 0x40001074, 0x00000001 },
    { 0x4000107C, 0x00000001 },
};

void board_clocks(void)
{
    unsigned i;


    for (i = 0; i < sizeof(clocks) / sizeof(clocks[0]); i++) {
        REG32(clocks[i].addr) = clocks[i].val;
    }
}

/* Panel power-up, ported from the stock routine at 0x0042BB84.
 *
 * Pins 11..14 are driven as outputs and pin 15 carries the panel's reset:
 * high, 5 ms, low, 10 ms, high, then 120 ms to let the controller come up.
 * Without this the ST7789 never leaves reset -- the backlight shines through
 * an uninitialised panel and the screen is a flat blue, whatever is sent.
 */
/* Pad setup of the six panel pins, taken verbatim from the stock table at
 * 0x00443A88 that its routine at 0x0042BB84 feeds to 0x00422304.
 *
 * Setting only the pin multiplexer is not enough: direction, pull, drive and
 * the initial level all have to be programmed too, or the bus never drives
 * the glass -- the controller happily accepts commands and the screen stays
 * a flat colour.
 *   pin, func, dir, pull, drive, pad, level   (0xFF means -1)
 */
static const struct {
    uint8_t pin, func, dir, pull, drive, pad, level;
} panel_pins[] = {
    { 11, 0x1F, 0xFF, 0x01, 0x05, 0x02, 0xFF },
    { 12, 0x21, 0xFF, 0x01, 0x05, 0x02, 0xFF },
    { 13, 0x20, 0xFF, 0x01, 0x05, 0x02, 0x00 },
    { 14, 0x19, 0xFF, 0x01, 0x05, 0x02, 0xFF },
    { 15, 0x1C, 0xFF, 0x01, 0x05, 0x02, 0xFF },
    { 28, 0x1C, 0xFF, 0x01, 0x05, 0x02, 0x00 },
};

void board_panel_gpio(void)
{
    unsigned i;
    for (i = 0; i < sizeof(panel_pins) / sizeof(panel_pins[0]); i++) {
        rom_pinmux(panel_pins[i].pin, panel_pins[i].func);
        gpio_out(panel_pins[i].pin, panel_pins[i].level ? 1u : 0u);
    }
}

/* Panel supply enable.  Recorded with src/tools/trace_gpio.py: the very
 * first pin operations of the stock boot, before any panel configuration,
 * are pin 4 driven low and pin 27 made an input.  Without pin 4 the panel
 * never answers -- the controller takes commands, the backlight shines
 * through, and the screen stays a flat colour no matter what is sent.
 * This was the piece that porting individual routines kept missing. */
/* Pad control, 0x40080000: 64 words, one per pad.  A stock boot has every
 * one at 0x00004084, a standalone boot of ours left them at 0x00000080 --
 * two enable bits short.  That single uniform difference, found by diffing
 * the register space, is why the panel ignored everything we sent: the
 * controller was driving pads that were not enabled.  The stock reaches this
 * state through its own pad routine (0x00438CE8), which is app code and not
 * safe to call before its C runtime has run, so write the registers. */
#define PAD_CTRL      0x40080000u
#define PAD_CTRL_N    64u
#define PAD_CTRL_VAL  0x00004084u

void board_pads(void)
{
    unsigned i;
    for (i = 0; i < PAD_CTRL_N; i++) {
        REG32(PAD_CTRL + i * 4u) = PAD_CTRL_VAL;
    }
}

void board_panel_power(void)
{
    gpio_out(4, 0);                   /* low enables the panel supply */
    gpio_in(27);
}

/* The knob and the button.
 *
 * These were dead in our image, and not because anything was broken: the
 * stock firmware configures them at 1.75 to 1.96 s of its boot, while our
 * trampoline takes over at 0.16 s.  The configuration simply never
 * happened, so the pins floated -- which is also where the "phantom
 * detents" came from that had the encoder switched off.
 *
 * Replayed exactly as the stock does it (src/tools/trace_gpio.py), input
 * with pull 2:
 *     pin 19  from 0x0041A2E0     pair, the rotary encoder
 *     pin 18  from 0x0041A30A
 *     pin 29  from 0x0040EF34     on its own, the button
 *     pin 30  from 0x0041780C     pair, aber NICHT das Rad -- s.u.
 *     pin 31  from 0x00417846
 *
 * Pin 30 und 31 standen hier lange als "das Raederpaar".  Das war die
 * erste Vermutung aus dem Bootmitschnitt, und sie war falsch: das Rad
 * haengt an 18/19 (plat_hs6621.c).  30 und 31 sind die beiden
 * Statusleitungen des Ladereglers -- siehe board_charge_tick unten.
 */
#define BOARD_KEY_MASK ((1u << 18) | (1u << 19) | (1u << 29) \
                        | (1u << 30) | (1u << 31))

void board_buttons(void)
{
    rom_gpio_pull(BOARD_KEY_MASK, 2);
    rom_gpio_dir(BOARD_KEY_MASK, 0);
}


/* ---- Ladeerkennung ----
 *
 * Die Stock-Firmware hat eine, und sie laesst sich wortgenau nachlesen:
 * ihr eigenes Protokoll kennt die Zeilen "[CHARGE] in", "[CHARGE] full"
 * und "[CHARGE] out" (0x00438FB0..0x00438FEC).  Die Texte haengen an
 * keinem Literalpool, sondern an einem ADR -- deshalb fand die Suche
 * nach Verweisen zunaechst nichts; der Zeiger entsteht erst aus dem
 * Programmzaehler, und die Routine steht unmittelbar davor.
 *
 * Sie heisst 0x00438F18 und entscheidet aus zwei entprellten Flaggen:
 *
 *     Flagge A == 1 und B == 0   ->  "in"    es wird geladen
 *     Flagge A == 0 und B == 1   ->  "full"  der Akku ist voll
 *     sonst                      ->  "out"   kein Ladegeraet
 *
 * Die Flaggen fuellt der Entpreller (0x004178B8 fuer A, 0x00419660 fuer
 * B): er liest den Pin 30 ms nach der Flanke noch einmal und setzt die
 * Flagge auf das INVERSE des Pegels -- die Leitungen sind also aktiv
 * LOW.  Der Treiber selbst (0x004177E0) legt beide als Eingang mit
 * Pull-up an, A ueber die Maske 0x40000000, B ueber 0x80000000.
 *
 * Damit ist die Beschaltung die eines TP4056-artigen Laders:
 *
 *     Pin 30 = CHRG    low, solange geladen wird
 *     Pin 31 = STDBY   low, wenn der Akku voll ist
 *     beide high       nichts angesteckt
 *
 * Nachgemessen am laufenden Geraet ohne Ladekabel: beide Pins lesen 1,
 * und im Pull-up-Satz (PMU+0x34) stehen die Bits 30 und 31.
 *
 * Hier wird NICHT mit Unterbrechungen gearbeitet wie im Stock, sondern
 * im Takt mitgelesen: board_charge_tick bekommt das GPIO-Eingangswort,
 * das der Tastenscan ohnehin schon geholt hat.  Das kostet ein paar
 * Befehle je Millisekunde, braucht keinen Zeitgeber, keinen zweiten
 * Pull-up und vor allem keinen zusaetzlichen Unterbrecher -- Wiegen,
 * Bildaufbau und Schlaf bleiben unberuehrt.  Die beiden Pins versorgt
 * board_buttons seit jeher mit Pull-up, am gemessenen Schlafstrom
 * aendert sich also auch nichts. */
#define CHG_PIN_LAEDT  30u             /* CHRG  -- low heisst: laedt */
#define CHG_PIN_VOLL   31u             /* STDBY -- low heisst: voll */
/* 120 Takte sind 120 ms.  Der Stock entprellt mit 30; hier darf es
 * laenger sein, weil niemand darauf wartet, und je breiter das Fenster,
 * desto ruhiger steht die Anzeige, wenn ein Lader gegen Ende der Ladung
 * zwischen "laedt" und "voll" pendelt. */
#define CHG_SETTLE     120u

volatile uint8_t board_charge;         /* 0 nichts, 1 laedt, 2 voll */
static uint8_t chg_kandidat, chg_dauer;

/* ---- Die Akkuspannung, wirklich gemessen ----
 *
 * Bis hierher stand auf dem Bild eine Zahl, die keine Messung war.
 * plat_init las einmal 0x400A2078 und rechnete sie mit 840/401 in
 * Millivolt um; der Faktor war an genau dieses eine Ergebnis angepasst
 * worden und das Ergebnis war ein Lesefehler: 0x40001074 und 0x4000107C
 * -- die Taktfreigabe der Analogschnittstelle -- stehen nach
 * board_clocks() auf 1, also AUS, und ein Lesezugriff auf den
 * abgeschalteten Wandler liefert KEINEN Fehler, sondern fuer JEDES
 * Register denselben Wert.  Nachgemessen: 32 Register hintereinander
 * lasen 0x000007D5, auch die reservierten.  Die 2005 war dieser
 * Blindwert, die 4,21 V auf dem Display seine Umrechnung.  Die Anzeige
 * hat sich nie bewegt, weil es nie eine Messung gab.
 *
 * Mit eingeschaltetem Takt sind die Register unterscheidbar
 * (0x50483081, 0x17820002, 0xDEADBEAF in den reservierten), und eine
 * Wandlung laesst sich anstossen.  Die Reihenfolge ist penibel: ein
 * START auf einen nicht gestarteten Wandler legt dessen Bus lahm, und
 * dann liest wieder alles denselben Blindwert -- genau die Falle, in
 * der die erste Messreihe steckenblieb.  Ein STOP holt ihn zurueck.
 *
 * Der Akku haengt an KANAL 10.  Kanal 2 war ein Irrweg: dessen
 * Einstellung steht nach dem Hochlauf tatsaechlich im Register, nur
 * gehoert sie zur Kalibrierung und nicht zur Akkumessung -- das SDK
 * nennt Kanal 2 ADC_CHANNEL_CHIP_VCM, die interne Mittenspannung.  Eine
 * Spannungsreihe von 4,20 bis 3,70 V hat es entschieden: Kanal 2 stand
 * auf 749 Zaehlwerten, unbewegt, Kanal 10 lief von 2713 auf 2396.
 *
 * Kanal 10 richtet der Stock nicht dauerhaft ein -- seine Messung
 * (0x00422630 -> 0x0040594C -> 0x0040639C) faehrt den Wandler jedesmal
 * hoch und wieder herunter.  Die Kanaleinstellung wird darum hier
 * gebaut, genau wie ihr Vorbild (0x00405880) sie baut:
 *
 *     Bits 28-31  INN_GP       2
 *     Bits  8-9   CLK_SEL      0
 *     Bits  4-7   VCM_GP       6   (der kalibrierte Zweig)
 *     Bit   3     AUTO_COMPEN  1
 *     Bit   2     SCAL_GP      1   zusammen mit GTUNE: Verstaerkung 0,25
 *     Bits  0-1   GTUNE_GP     1
 *
 * Die uebrigen Bits gehoeren nicht dazu; die Schreibmaske 0xF00033FF
 * steht so im Vorbild und laesst sie stehen.
 */
#define PSO_REG_UPD     0x4000100Cu
#define PSO_ANA_IF_AHB  0x40001074u
#define PSO_ANA_IF_CLK  0x4000107Cu
#define ADC_INTR        0x400A2000u
#define ADC_INTR_MSK    0x400A2004u
#define ADC_CFG0        0x400A2010u
#define ADC_CFG1        0x400A2014u
#define ADC_CFG2        0x400A2018u
#define ADC_CH_CFG(c)   (0x400A2030u + 4u * (c))
#define ADC_CH_DATA(c)  (0x400A2070u + 4u * (c))
#define ADC_BAT_CH      10u
#define ADC_START       0x01u
#define ADC_STOP        0x10u
#define ADC_CFG_MASKE   0xF00033FFu    /* was adc_add_channel ueberhaupt setzt */
#define ADC_CH_CFG_BAT  0x2000006Du    /* INN 2, VCM 6, COMPEN, SCAL+GTUNE */

/* Die PSO-Register uebernehmen erst auf Handschlag.  Beide Schleifen
 * sind begrenzt: haengenbleiben darf hier nichts, die Messung ist nur
 * eine Anzeige. */
static void pso_uebernehmen(void)
{
    unsigned n;

    REG32(PSO_REG_UPD) = 0x08u;                  /* Statusbits loeschen */
    for (n = 0; n < 1000u && REG32(PSO_REG_UPD); n++) {
    }
    REG32(PSO_REG_UPD) = 0x03u;                  /* CPU und XTAL32M */
    for (n = 0; n < 1000u && !(REG32(PSO_REG_UPD) & 0x30u); n++) {
    }
}

static void ana_takt(unsigned an)
{
    REG32(PSO_ANA_IF_AHB) = an ? 0u : 1u;        /* 0 heisst an */
    REG32(PSO_ANA_IF_CLK) = an ? 0u : 1u;
    pso_uebernehmen();
}

/* Einrichtung, einmal.
 *
 * Der Takt bleibt danach an.  Ihn vor jeder Messung ein- und hinterher
 * wieder auszuschalten war der erste Versuch und ging schief: ueber SWD
 * lagen zwischen den Schritten Millisekunden und es lief, in der
 * Firmware liegen Mikrosekunden dazwischen und der Wandler lieferte
 * Unsinn.  Die Analogschnittstelle braucht nach dem Einschalten Zeit,
 * und die bekommt sie hier einmal statt jede Sekunde neu.  Im Schlaf
 * nimmt die Energieverwaltung die Analogseite ohnehin herunter.
 *
 * Pruefhilfen: board_adc_intr und board_adc_cfg stehen in den Messungen
 * zum Nachlesen ueber SWD. */
volatile uint32_t board_adc_intr, board_adc_cfg, board_adc_fehler;

void board_adc_init(void)
{
    uint32_t cfg;

    ana_takt(1);
    rom_delay_ms(2);
    REG32(ADC_CFG0) = ADC_STOP;        /* erst anhalten, sonst haengt der Bus */
    cfg = REG32(ADC_CH_CFG(ADC_BAT_CH));
    cfg = (cfg & ~ADC_CFG_MASKE) | (ADC_CH_CFG_BAT & ADC_CFG_MASKE);
    REG32(ADC_CH_CFG(ADC_BAT_CH)) = cfg;
    board_adc_cfg = cfg;
    REG32(ADC_CFG1) = 0x17820002u;
    REG32(ADC_CFG2) = 0x00010000u | (1u << (ADC_BAT_CH + 1u));
    REG32(ADC_INTR_MSK) = 0u;          /* der Kern will davon nichts wissen */
    REG32(ADC_INTR) = 0x1FFFFu;
    rom_delay_ms(2);
}

/* Eine Messung.  Gibt die Rohzaehlwerte oder 0, wenn der Wandler nicht
 * geantwortet hat. */
uint32_t board_battery_raw(void)
{
    uint32_t v;
    unsigned n;

    REG32(ADC_INTR) = 0x1FFFFu;
    REG32(ADC_CFG0) = ADC_START;
    for (n = 0; n < 200000u; n++) {
        if (REG32(ADC_INTR) & (1u << ADC_BAT_CH)) {
            break;
        }
    }
    board_adc_intr = REG32(ADC_INTR);
    v = REG32(ADC_CH_DATA(ADC_BAT_CH)) & 0xFFFFu;
    REG32(ADC_CFG0) = ADC_STOP;
    if (n >= 200000u) {
        board_adc_fehler++;
        return 0u;
    }
    return v;
}

void board_charge_tick(uint32_t in)
{
    unsigned laedt = (~in >> CHG_PIN_LAEDT) & 1u;
    unsigned voll = (~in >> CHG_PIN_VOLL) & 1u;
    /* Genau die Tabelle des Stocks, beide Leitungen zugleich aktiv
     * eingeschlossen: das kann der Lader nicht, und wenn doch, dann ist
     * die Aussage keine. */
    unsigned s = (laedt && !voll) ? 1u : ((voll && !laedt) ? 2u : 0u);

    if (s != chg_kandidat) {
        chg_kandidat = (uint8_t)s;
        chg_dauer = 0u;
    } else if (chg_dauer < CHG_SETTLE) {
        if (++chg_dauer == CHG_SETTLE) {
            board_charge = (uint8_t)s;
        }
    }
}


/* ---- going to sleep ----
 *
 * The mask ROM owns the power management: rom_sleep(mode) at 0x001063A8
 * dispatches four levels, and level 3 is the one the stock uses to switch
 * itself off.  Which pins may wake it is a PMU group the stock's own
 * diagnostic names:
 *
 *   [PMU] wakeup_pin=%08X(cur_level=%08X sleep_level=%08X)
 *   [PMU] pull_up=%08X(cur_level=%08X) pull_down=%08X(cur_level=%08X)
 *
 * at 0x400E0098, 0x400E001C, 0x400E0034 and 0x400E00A8.  While the chip
 * sleeps the PMU holds the pads, so the pulls matter as much as the mask.
 * The sleep level is the level the pin rests at; the wake is the change
 * away from it.  Read out of the running stock, which puts 0xE8000000
 * into both the mask and the level -- pins 27, 29, 30 and 31 held high.
 */
#define PMU_WAKE_MASK  0x400E0098u
#define PMU_WAKE_LEVEL 0x400E001Cu
#define PMU_PULL_UP    0x400E0034u
#define PMU_PULL_DOWN  0x400E00A8u

/* Arm the pins that may wake the chip.
 *
 * The stock does this through its own helper at 0x00438CE8, which takes
 * a pin mask and a mode and touches exactly two registers:
 *
 *   mode 0:  mask |= pins;  level |= pins    -- wake on a rising pin
 *   mode 1:  mask |= pins;  level &= ~pins   -- wake on a falling pin
 *   mode 2:  mask &= ~pins                   -- disarm
 *
 * So +0x1C is not "the level while asleep" but the level that wakes.
 * Measured on this board: with the level cleared -- wake on a falling
 * pin -- the chip came straight back up, so these pads rest low while it
 * sleeps.  The level is therefore set, as the stock does for 27, 30 and
 * 31: the wake is a pin going high.
 *
 * Only the named pins are touched.  Writing the stock's whole pull-up
 * field (0xEC020743) and clearing every pull-down with it cost 19 mA in
 * sleep against 112 uA for this; something on those pads draws when it
 * is pulled or left to float, and the board's schematic is not known.
 */
/* 0: the stock's whole level 3 body at 0x4B0.  Other bits pick the
 * bench variants; board_power_off_ex() lists them. */
/* 0 = Auslieferung.  Bits waehlen Prueffwege; board_power_off_ex()
 * zaehlt sie auf.  Bit 15 laesst den externen Flash wach (kostet 9 uA),
 * Bit 29 laesst den Watchdog laufen, damit die Waage sich zum Messen
 * selbst weckt, Bit 30 nimmt den Weckpin-Satz der Stock-Firmware weg. */
/* VERSUCH: Taktvorlauf nur bis Stufe 4 -- alles ausser sys_clk(1).
 *
 * Die 14 s nach dem Tastendruck sind die Wartezeiten der
 * Flash-Initialisierung im ROM (0x0010AB80/AB94/ABA2: 50+50+10 ms,
 * zweimal gerufen) bei heruntergefahrenem Takt.  Das ROM koennen wir
 * nicht aendern, also darf der Takt nicht herunter.  Bits 20-23
 * waehlen die Stufe. */
/* VERSUCH, EINE Variable: Bit 15 laesst den externen Flash wach.
 *
 * Unser Aus-Pfad schickt ihn sonst mit 0xB9 in den Tiefschlaf.  Der
 * ROM-Boot setzt ihn beim Hochlauf wieder auf (0x0010AAE0 mit idx 1)
 * und wartet darin 50 + 10 ms -- wenn der Baustein nicht antwortet,
 * koennte das laenger dauern oder in den Fehlerweg laufen.  Kostet
 * 9 uA (54,5 statt 45,3), ist aber die einzige Aenderung in diesem
 * Bau. */
/* 0 = Auslieferung.  Bit 15 (externer Flash bleibt wach) ist als Ursache
 * der 15 s AUSGESCHLOSSEN: damit gemessen 15,1 s, also unveraendert --
 * und es kostet 9 uA.  Protokoll in .scratch/zustand.log. */
volatile uint32_t board_sleep_mode;
/* Der Weckpin-Satz der Stock-Firmware: 27, 30 und 31.  Siehe
 * board_wake_on -- zum Eingrenzen einzeln abschaltbar. */
volatile uint32_t board_wake_satz = 0xC8000000u;
/* Wie weit der Vorspann des Neustart-Schlafs gehen darf.
 *
 *   0  gar nicht          gemessen 736 uA, stabil, kein Haenger
 *   1  clk_mode(2) + notify(0,3)
 *   2  dazu clk_off(3)            Peripherietakte
 *   3  dazu PMU+0x60 |= 0x300000
 *   4  dazu osc_off()             32-MHz-Oszillator aus
 *   5  dazu sys_clk(1)            Kern auf langsamen Takt
 *
 * Warum das ueberhaupt stufenweise sein muss: die Schlafroutine des
 * ROM liegt im ARBEITSSPEICHER (0x000004B0), nicht im Flash -- und zwar
 * genau deshalb, weil nach osc_off() und sys_clk(1) der Flash keinen
 * brauchbaren Takt mehr hat.  Unsere Funktion laeuft aus dem Flash, der
 * naechste Befehlsabruf nach dem Abschalten kann also ins Leere gehen.
 * Gemessen: mit vollem Vorspann (5) haengt der Aus-Pfad bei 1,0 bis
 * 3,6 mA, bis der Wachhund nach 15 s zuruecksetzt -- was sich anfuehlt
 * wie "wacht von alleine auf" --, waehrend derselbe Code gelegentlich
 * doch durchkam und dann 0,2 uA erreichte.  Diese Launenhaftigkeit ist
 * die Unterschrift eines Befehlsabrufs, der vom Puffer abhaengt. */

static void ext_flash_cmd(uint32_t cmd);

void board_wake_on(uint32_t pins)
{
    /* The stock's own wake configuration, read out of it while asleep.
     *
     * Mask and level both 0xC8000000 -- pins 27, 30 and 31 -- with its
     * pull-up field.  Tried on its own this woke the chip the instant it
     * slept; that was the stale pending flag on pin 27, which is now
     * cleared before the sleep.  The two together is the combination
     * that was never tested. */
    /* And the button, on the other edge.
     *
     * The level register is the polarity, not a condition: pin 27 sits
     * high while the scale idles, is armed here with its level bit set,
     * and the chip still sleeps -- so what wakes it is the transition,
     * and the bit says which way.  A press pulls pin 29 down
     * (plat_hs6621.c), so pin 29 is armed with its level bit clear. */
    /* Only the button, not the stock's whole set.
     *
     * 0xC8000000 -- pins 27, 30 and 31 -- was copied from the stock
     * because its press reaches one of them.  Ours does not need them:
     * pin 29 is the pad this firmware reads, and a simulated press on it
     * wakes the chip.  Keeping the other three armed cost current in the
     * one measurement that counts: with no probe on the board those pads
     * are not driven by anything, and the sleep showed a 0.55 ms pulse
     * 82 times a second -- 11 uA of the mean -- which disappears from
     * the probe-attached measurement, where the probe holds those lines
     * quiet.  Spurious edges on a floating armed pad, in other words.
     * Bit 30 of board_sleep_mode puts the old set back for comparison. */
    /* And the stock's own set stays armed with it.
     *
     * Arming only pin 29 was tried, because the probe-free sleep shows a
     * pulse that the probe-attached one barely has and a floating armed
     * pad would explain it.  It made things worse, not better: the
     * sleep came out at 1.95 mA on one run and 48 uA on the next, and
     * the chip woke by itself after about 90 seconds.  Whatever
     * 0xC8000000 does for the chip, it does it reliably. */
    /* Nur die Pins, die auch jemand treibt -- Herstellerregel.
     *
     * Die Energieverwaltungs-Dokumentation von Onmicro nennt zwei
     * Bedingungen, die wir verletzt haben: sleep_level muss der
     * RUHEzustand des armierten Pins sein, und cur_level muss beim
     * Einschlafen gleich sleep_level sein -- sonst schlaeft der Chip
     * nicht ein oder wacht sofort wieder auf.  Die Stock-Firmware
     * armiert 0xC8000000, also 27, 30 und 31; in unserem Aufbau treibt
     * diese drei niemand, sie haengen frei.  Das war der 0,55-ms-Puls
     * 82 mal je Sekunde in der sondenfreien Messung, und es macht die
     * Weckbedingung unerfuellbar.  Also nur noch die Taste.  Bit 30 von
     * board_sleep_mode legt den alten Satz zum Vergleich zurueck. */
    /* Der Weckpin-Satz der Stock-Firmware ist Pflicht, nicht Zierde.
     *
     * Nur Pin 29 zu armieren klingt nach der Herstellerregel richtig --
     * sleep_level muss der Ruhezustand sein, und Pin 29 ruht high
     * (0x41200000 gemessen).  Trotzdem schlaeft der Chip damit nicht
     * mehr ein: der Strom bleibt bei 1,98 mA statt 45 uA.  Mit
     * 0xC8000000 schlaeft er.  Und PMU+0x1C steht nach dem Boot der
     * Stock-Firmware auf 0x08000000, ihr Weckpin-Satz ist 0xC8000000 --
     * Pin 29 kommt darin gar nicht vor.  Die Taste weckt also ueber 27,
     * 30 oder 31, und Pin 29 ist nur der Pin, an dem wir sie LESEN.
     * Bit 30 nimmt den Satz zum Vergleich wieder weg. */
    /* PRUEFHILFE, feiner als Bit 30: welche der drei armiert werden.
     *
     * Der Schlaf wuerfelt: mal 45,0 uA flach, mal 50 bis 62 uA mit einem
     * Puls von 444 uA in JEDEM 100-ms-Fenster.  Das ist nicht neu und
     * nicht von dieser Sitzung -- es steht schon in den Mitschnitten vom
     * 11. Dezember.  Verdacht ist das Pad, das frei haengt und armiert
     * ist.  Ueber SWD vor dem Einschlafen setzbar, um die drei einzeln
     * auszuschliessen. */
    if (!(board_sleep_mode & 1073741824u)) {
        pins |= board_wake_satz;
    }
    REG32(PMU_PULL_UP) |= pins;
    REG32(PMU_PULL_DOWN) &= ~pins;
    REG32(PMU_WAKE_MASK) |= pins;
    if (board_sleep_mode & 16384u) {
        REG32(PMU_WAKE_LEVEL) &= ~pins;        /* bench: falling edge */
    } else {
        REG32(PMU_WAKE_LEVEL) |= pins;         /* the release wakes */
    }
}

/* Drive one pad, for bench measurements. */
void board_gpio_set(unsigned pin, unsigned level)
{
    gpio_out(pin, level);
}

volatile uint32_t dbg_off_state, dbg_off_gpio, dbg_off_iter;
/* Set from the debugger to stand in for a press, so the way back can be
 * checked without a finger at the bench. */
volatile uint32_t dbg_off_wake;

static void (*const rom_idle)(uint32_t) =
    (void (*)(uint32_t))(0x001063A8u | 1u);

/* ---- the stock's own deep sleep ----
 *
 * Found by sampling the running stock's PC: half the samples sat at
 * 0x0000049A with the return address in the mask ROM.  Code at address
 * 0x4xx, with the scatter table of the stock application explaining it:
 * three of its five entries load into the low RAM alias of 0x20000000 --
 * 0x00457E34 -> 0x00000000 (0x140, the vector table), 0x00457F74 ->
 * 0x00000140 (0x1518) and 0x0045948C -> 0x00001658 (0x254).  Those
 * 6.3 KB are the power management itself, deliberately in RAM because
 * the sequence gates the flash clock on the way down.  This firmware
 * starts its own RAM at 0x20002000 (regions.ld) precisely to leave them
 * alone, so they are still resident and simply callable.
 *
 * 0x000003AC is sleep_enter(level), registered with the mask ROM at
 * boot (0x001065C4 stores it to 0x2000F5D8):
 *
 *     level 1  SCR = 0, wfi                   the idle between tasks
 *     level 2  SCR = 4, local routine 0x2FA
 *     level 3  SCR = 4, then 0x4B0 -- this one
 *     level 4  tail call to ROM 0x00105AC8(2)
 *
 * and 0x000004B0 is the deep sleep that comes back:
 *
 *     0x00106C08(2), 0x001065D0(0,3), 0x00108550(3), 0x00105C2C,
 *     0x00105AC8(1), PMU+0x60 |= 0x300000, then ROM 0x00106A84 --
 *     which saves MSP, writes 2 to PMU+0xF0, executes the wfi, waits
 *     for the status field at the top of PMU+0x60 to read 7 and
 *     restores MSP -- and then unwinds: PMU+0x60 to 0x100000,
 *     0x00105BA0(1), 0x001046C0, 0x00108614(3), 0x001065D0(1,3),
 *     PMU+0x64 without and with 0x2000 around 0x00106CAC(2),
 *     0x00105C68, 0x001065D0(2,3).
 *
 * What this firmware had instead was rom_sleep(3) at 0x001063A8, the
 * mask ROM's own entry.  It ends in rom_deep(0, flag) and always resets
 * on the way out, and it reaches 88 uA -- never the stock's 45, because
 * the clock and regulator work above happens in the RAM routine, not in
 * the ROM one.  SCR.SLEEPDEEP, which the ARM core needs to leave the
 * run state at all, is set in the RAM routine's prologue and was never
 * set here.
 */
#define SCR_ADDR  0xE000ED10u

#define STOCK_RAM_VEC_SRC  0x00457E34u   /* -> 0x00000000, 0x140 bytes */
#define STOCK_RAM_CODE_SRC 0x00457F74u   /* -> 0x00000140, 0x1518 bytes */
#define STOCK_RAM_TAIL_SRC 0x0045948Cu   /* -> 0x00001658, 0x254 bytes */

#define STOCK_SLEEP_ENTER  0x000003ACu   /* sleep_enter(level) */
#define STOCK_SLEEP_DEEP   0x000004B0u   /* the level 3 body */
#define STOCK_NOTIFY_PTR   0x2000F8E4u   /* optional hook, ROM owned RAM */

volatile uint32_t dbg_ram_restored;
/* Bench: keep the debug interface alive through the off path.  A core
 * with C_DEBUGEN set will not sleep deeply, so this costs the current
 * reading -- but it is the only way to see where the sequence goes,
 * because the alternative is a chip that cannot be halted. */
volatile uint32_t board_keep_debug;
/* 0: the stock's whole level 3 body at 0x4B0.  1: only the mask
 * ROM's wfi block at 0x00106A84. */


/* Breadcrumbs that survive a reset.
 *
 * The off path ends with the debug interface released, so the moment it
 * goes wrong there is no way to ask the chip where it got to: a halt
 * fails and a reset wipes .bss.  These four words sit in the last 32
 * bytes of our RAM window, which only the level arena ever uses and
 * which no startup code clears, so they can be read back afterwards. */
/* Above the stock application's RAM.
 *
 * The first try put these at the top of our own window, 0x2000DFE0, and
 * they read back as zero every time: the stock's scatter table fills
 * 0x2000378C to 0x2000E368 on its way to our hook, so every boot wipes
 * them.  0x2000E800 is past that end and below the mask ROM's own
 * variables (0x2000F5C8 and up), and nothing there is touched by a
 * boot. */
#define MARK_BASE 0x2000E800u
#define MARK(n)   do { REG32(MARK_BASE) = 0x5A5A0000u | (uint32_t)(n);                        REG32(MARK_BASE + 4u)++; } while (0)

/* Put the three low RAM blocks back, if anything moved them.
 *
 * They should be untouched -- nothing of this firmware is linked below
 * 0x20002000 -- but the sleep runs out of them, so it is worth the
 * sixteen compares: a stray write there would otherwise show up as a
 * chip that never wakes.
 */
static void ram_copy(uint32_t dst, uint32_t src, uint32_t len)
{
    uint32_t i;

    for (i = 0; i < len; i += 4u) {
        REG32(dst + i) = REG32(src + i);
    }
}

static void stock_ram_check(void)
{
    const uint32_t *ram = (const uint32_t *)STOCK_SLEEP_DEEP;
    const uint32_t *img = (const uint32_t *)
        (STOCK_RAM_CODE_SRC + (STOCK_SLEEP_DEEP - 0x140u));
    unsigned i;

    for (i = 0; i < 16u; i++) {
        if (ram[i] == img[i]) {
            continue;
        }
        /* Reload all three; the vector table goes first because the
         * sleep leaves the core's own table alone (VTOR points at our
         * own, startup_hs6621.c) and only the ROM handlers read from
         * there. */
        ram_copy(0x00000000u, STOCK_RAM_VEC_SRC, 0x140u);
        ram_copy(0x00000140u, STOCK_RAM_CODE_SRC, 0x1518u);
        ram_copy(0x00001658u, STOCK_RAM_TAIL_SRC, 0x254u);
        dbg_ram_restored++;
        return;
    }
}

/* The deepest of the three, rebuilt from the other half of the stock's
 * level 3.
 *
 * sleep_enter(3) at 0x000003F6 asks the mask ROM at 0x00106564 which way
 * to go.  Zero takes 0x000004B0, the sleep that comes back; anything else
 * walks the sequence below and ends in rom_deep(0, flag) at 0x00105DEC,
 * which does not come back -- its tail writes AIRCR = 0x05FA0001, so the
 * wake is a reset.  That costs nothing here: this firmware reboots out of
 * its off state anyway.
 *
 * The flag is the byte the ROM reads at 0x00106594, and inside rom_deep it
 * gates PMU+0x54 |= trim|0x10 and PMU+0x00 |= 0x10000 then 0x1000000 with
 * two wait loops: the core moving onto the retention regulator.  With the
 * flag clear the same path is the plain one, which is what rom_sleep(3)
 * reached before -- 88 uA.  0x0010AFF0(4, 0x80000, 1 << 19) in front of it
 * is what the stock writes on this branch.
 */
static void stock_retention_sleep(unsigned flag)
{
    void (*const clk_mode)(uint32_t) = (void (*)(uint32_t))(0x00106C08u | 1u);
    void (*const notify)(uint32_t, uint32_t) =
        (void (*)(uint32_t, uint32_t))(0x001065D0u | 1u);
    void (*const clk_off)(uint32_t) = (void (*)(uint32_t))(0x00108550u | 1u);
    void (*const osc_off)(void) = (void (*)(void))(0x00105C2Cu | 1u);
    void (*const sys_clk)(uint32_t) = (void (*)(uint32_t))(0x00105AC8u | 1u);
    void (*const areg_set)(uint32_t, uint32_t, uint32_t) =
        (void (*)(uint32_t, uint32_t, uint32_t))(0x0010AFF0u | 1u);
    void (*const rom_deep)(uint32_t, uint32_t) =
        (void (*)(uint32_t, uint32_t))(0x00105DECu | 1u);

    clk_mode(3u);
    notify(0u, 3u);
    clk_off(3u);
    osc_off();
    sys_clk(1u);
    REG32(0x400E0060u) |= 0x300000u;
    if (flag) {
        areg_set(4u, 0x80000u, 1u << 19);
    }
    rom_deep(0u, flag);
}

/* 0x000004B0 rebuilt in C, so something can be put in front of the wfi.
 *
 * Every call in it is a mask ROM address, so the RAM routine is not
 * needed to reproduce it -- and this way the retention switch out of
 * rom_deep (0x00105DEC) can go between the clock work and the sleep,
 * which is the one place the stock never puts it: its own level 3 picks
 * either the sleep that comes back (0x4B0, no retention) or the one that
 * resets (rom_deep, with retention), never both.
 *
 * The retention block, read out of 0x00105DEC at 0x00105E2E:
 *
 *     areg_clear(4, 0x40000)
 *     trim = areg_trim()                 0x0010B0D8, areg(1) & 0x1FFF
 *     PMU+0x54 |= trim | 0x10
 *     PMU+0x00 |= 0x10000
 *     PMU+0x00 |= 0x1000000
 *     wait for bit 24 of PMU+0x00 to clear
 *     wait for bit 0 of PMU+0xC0 to clear
 *     areg_set(0, 8)
 *
 * which is the core moving onto the retention regulator.  The target is
 * the 82 Hz pulse in the sleep -- 0.55 ms at 446 uA every 12.2 ms, worth
 * 11 uA of the mean -- which has the shape of a switching regulator
 * keeping its output up under a light load.
 */
static void stock_deep_sleep_c(unsigned retention)
{
    void (*const clk_mode)(uint32_t) = (void (*)(uint32_t))(0x00106C08u | 1u);
    void (*const notify)(uint32_t, uint32_t) =
        (void (*)(uint32_t, uint32_t))(0x001065D0u | 1u);
    void (*const clk_off)(uint32_t) = (void (*)(uint32_t))(0x00108550u | 1u);
    void (*const osc_off)(void) = (void (*)(void))(0x00105C2Cu | 1u);
    void (*const sys_clk)(uint32_t) = (void (*)(uint32_t))(0x00105AC8u | 1u);
    void (*const wfi_block)(void) = (void (*)(void))(0x00106A84u | 1u);
    void (*const clk_on)(uint32_t) = (void (*)(uint32_t))(0x00108614u | 1u);
    void (*const rom_105BA0)(uint32_t) =
        (void (*)(uint32_t))(0x00105BA0u | 1u);
    void (*const rom_1046C0)(void) = (void (*)(void))(0x001046C0u | 1u);
    void (*const rom_106CAC)(uint32_t) =
        (void (*)(uint32_t))(0x00106CACu | 1u);
    void (*const rom_105C68)(void) = (void (*)(void))(0x00105C68u | 1u);
    void (*const areg_clear)(uint32_t, uint32_t) =
        (void (*)(uint32_t, uint32_t))(0x0010B00Cu | 1u);
    void (*const areg_set)(uint32_t, uint32_t) =
        (void (*)(uint32_t, uint32_t))(0x0010B022u | 1u);
    uint32_t (*const areg_trim)(void) =
        (uint32_t (*)(void))(0x0010B0D8u | 1u);

    clk_mode(2u);
    notify(0u, 3u);
    clk_off(3u);
    osc_off();
    sys_clk(1u);
    REG32(0x400E0060u) |= 0x300000u;
    if (retention) {
        uint32_t guard;

        areg_clear(4u, 0x40000u);
        REG32(0x400E0054u) |= areg_trim() | 0x10u;
        REG32(0x400E0000u) |= 0x10000u;
        REG32(0x400E0000u) |= 0x1000000u;
        for (guard = 1000000u; guard && (REG32(0x400E0000u) & 0x1000000u);
             guard--) {
        }
        for (guard = 1000000u; guard && (REG32(0x400E00C0u) & 1u); guard--) {
        }
        areg_set(0u, 8u);
    }
    wfi_block();
    REG32(0x400E0060u) = (REG32(0x400E0060u) & ~0x300000u) | 0x100000u;
    rom_105BA0(1u);
    rom_1046C0();
    clk_on(3u);
    notify(1u, 3u);
    REG32(0x400E0064u) &= ~0x2000u;
    rom_106CAC(2u);
    REG32(0x400E0064u) |= 0x2000u;
    rom_105C68();
    notify(2u, 3u);
}

/* Eine RAM-residente Fassung der Folge wurde versucht, damit sich
 * clk_mode(3) statt clk_mode(2) ausprobieren laesst -- der tiefere Zweig
 * der Stock-Firmware uebergibt dort 3.  Eine Funktion in .data laesst
 * sich mit -g nicht uebersetzen (GAS: "leb128 operand is an undefined
 * symbol" fuer die Location-Views), und ohne eigenen Abschnitt im
 * Linkerskript ist es nicht sauber zu machen.  Der Entwurf liegt in
 * .scratch/ramfn.c; der Gewinn war ohnehin nur eine Vermutung.
 */
/* Der Schlaf, der zurueckkehren soll -- Taktarbeit in Stufen.
 *
 * 0x00106A84 allein kehrt zurueck: es sichert MSP nach 0x2000F5A0,
 * schreibt 2 in PMU+0xF0, macht das wfi und holt danach alles zurueck.
 * 0x000004B0 legt davor die Taktarbeit und danach die Wiederherstellung
 * -- und aus dem Aufwachen wird ein Reset, nach dem der kalte ROM-Boot
 * 500 ms in Zyklen abzaehlt und dabei 15 s braucht.
 *
 * Also stufenweise: tiefe nimmt mit, was billig ist, und laesst weg,
 * was den Reset verursacht.
 *   1  clk_mode(2) und die Rueckfrage
 *   2  dazu clk_off(3)         Peripherietakte
 *   3  dazu PMU+0x60 |= 0x300000
 *   4  dazu osc_off()
 *   5  dazu sys_clk(1)         = der ganze Vorspann von 0x4B0
 */
static void staged_deep_sleep(unsigned tiefe)
{
    void (*const clk_mode)(uint32_t) = (void (*)(uint32_t))(0x00106C08u | 1u);
    void (*const notify)(uint32_t, uint32_t) =
        (void (*)(uint32_t, uint32_t))(0x001065D0u | 1u);
    void (*const clk_off)(uint32_t) = (void (*)(uint32_t))(0x00108550u | 1u);
    void (*const osc_off)(void) = (void (*)(void))(0x00105C2Cu | 1u);
    void (*const sys_clk)(uint32_t) = (void (*)(uint32_t))(0x00105AC8u | 1u);
    void (*const wfi_block)(void) = (void (*)(void))(0x00106A84u | 1u);
    void (*const clk_on)(uint32_t) = (void (*)(uint32_t))(0x00108614u | 1u);
    void (*const rom_105BA0)(uint32_t) =
        (void (*)(uint32_t))(0x00105BA0u | 1u);
    void (*const rom_1046C0)(void) = (void (*)(void))(0x001046C0u | 1u);
    void (*const rom_106CAC)(uint32_t) =
        (void (*)(uint32_t))(0x00106CACu | 1u);
    void (*const rom_105C68)(void) = (void (*)(void))(0x00105C68u | 1u);

    if (tiefe >= 1u) {
        clk_mode(2u);
        notify(0u, 3u);
    }
    if (tiefe >= 2u) {
        clk_off(3u);
    }
    if (tiefe >= 3u) {
        REG32(0x400E0060u) |= 0x300000u;
    }
    if (tiefe >= 4u) {
        osc_off();
    }
    if (tiefe >= 5u) {
        sys_clk(1u);
    }
    wfi_block();
    if (tiefe >= 3u) {
        REG32(0x400E0060u) = (REG32(0x400E0060u) & ~0x300000u) | 0x100000u;
    }
    if (tiefe >= 5u) {
        rom_105BA0(1u);
        rom_1046C0();
    }
    if (tiefe >= 2u) {
        clk_on(3u);
    }
    if (tiefe >= 1u) {
        notify(1u, 3u);
        REG32(0x400E0064u) &= ~0x2000u;
        rom_106CAC(2u);
        REG32(0x400E0064u) |= 0x2000u;
        rom_105C68();
        notify(2u, 3u);
    }
}

/* Schlaf, aus dem das Wecken ein NEUSTART ist -- nicht ein
 * Wiedereinstieg.  Das ist die Loesung des 15-Sekunden-Problems.
 *
 * Warum der Wiedereinstieg nicht gehen KANN:
 *
 *   Der Tiefschlaf des ROM (0x000004B0) ruft co_cpu_suspend im
 *   Mask-ROM (0x00106A84).  Dort steht, Byte fuer Byte wie im SDK
 *   (coroutine/co_port_hs6621.c):
 *
 *     push {r0-r12,lr}          Registerstand auf den Stapel
 *     [0x2000F5A0] = MSP        Stapelzeiger sichern
 *     [0x400E00F0] = 2          CPU_STATUS: "beim Start wiedereinsteigen"
 *     wfi
 *
 *   Der Tastendruck startet den Chip neu, der Hochlauf sieht
 *   CPU_STATUS == 2 und springt in den Wiedereinstieg: Stapelzeiger aus
 *   0x2000F5A0 holen, {r0-r12,pc} vom Stapel zurueckholen, weiterlaufen
 *   als waere nichts gewesen.  Das setzt den geretteten Kontext der
 *   STOCK-Anwendung voraus -- den unser DOOM laengst ueberschrieben hat.
 *   Also springt er ins Leere und haengt bei 1 mA, bis der Wachhund nach
 *   13 s per Reset erloest; erst dieser zweite Start bringt in 2 s das
 *   Bild.  Gemessen: 15,2 s, davon 15,0 s bei konstant 1,08 mA.
 *
 *   Dass es ein Warten und keine langsame Rechnerei ist, ist belegt:
 *   eine Schleife von 8 Millionen Durchlaeufen im Hochlauf verlaengert
 *   den Kaltstart um 2,0 s und das Wecken um 2,6 s -- der Kern laeuft
 *   also mit vollem Takt.  Und das Abschalten des Wachhunds
 *   (WDT_KR_CFG = 0x6666) liess das Wecken ganz verschwinden: dann
 *   haengt er fuer immer.
 *
 * Der Ausweg ist im SDK vorgesehen: pmu_force_into_reboot_sleep_mode
 * (hardware/peripheral/pmu.c).  Dessen eigene Beschreibung:
 *
 *     "Power consumption is lower than the deep sleep mode.  All SRAM
 *      will be powered down.  But chip will be reboot from ROM when
 *      wakeup."
 *
 * Genau das wollen wir: kein Wiedereinstieg, sondern ein ehrlicher
 * Neustart -- und unser Abbild startet kalt in 2,0 s.  Dass die
 * Stock-Firmware es ebenso macht, sagt ihre Weckzeit von 1,4 s: ein
 * Wiedereinstieg waere in Millisekunden da, ein Neustart dauert genau
 * so lange.
 *
 * Diese Funktion kehrt nicht zurueck. */

/* ======================================================================
 * Der Schlaf, der wirklich tief wird UND als Neustart zurueckkommt.
 *
 * Alle Messungen zusammen ergeben genau diesen Bau:
 *
 *  - Der Neustart beim Wecken ist richtig: 0,2 uA im Schlaf und 0,3 s
 *    bis zum Bild, zweimal am Tastendruck belegt.  Der Wiedereinstieg
 *    ueber co_cpu_suspend dagegen haengt, weil er den Kontext der
 *    Stock-Firmware braucht, den unser DOOM ueberschrieben hat -- und
 *    der Wachhund erloest erst nach 15 s.  Das war die ganze Ursache
 *    der langen Weckzeit.
 *
 *  - Den Vorspann (Takte, Oszillator, langsamer Takt) kann unsere
 *    Funktion nicht selbst machen: sie laeuft aus dem Flash, und nach
 *    sys_clk(1) ist von dort kein Befehl mehr abrufbar.  Gemessen:
 *    Stufe 4 laeuft (743 uA), Stufe 5 haengt.  Genau deshalb liegt die
 *    Schlafroutine des ROM im ARBEITSSPEICHER (0x000004B0).
 *
 *  - Ohne diesen Vorspann bleibt der Chip bei 736 uA; mit ihm erreicht
 *    der ROM 45 uA.  Einzelne Register nachzubauen hat nichts gebracht
 *    (SLEEP_WO_32K: 786 uA, Wandler aus: 786 uA, CPU_STATUS=2: 786 uA
 *    und der Wiedereinstieg kommt zurueck).
 *
 * Also benutzen wir die Folge des ROM und tauschen nur ihren letzten
 * Aufruf: an 0x000004DA steht "bl 0x00106A84" (co_cpu_suspend).  Dort
 * biegen wir auf einen eigenen Rumpf im Arbeitsspeicher um, der die
 * Neustart-Flaggen setzt, auf das ROM umschaltet und das wfi macht --
 * ohne CPU_STATUS = 2, also ohne Wiedereinstieg.
 * ====================================================================== */

/* Der Rumpf, der im Arbeitsspeicher laeuft.
 *
 * In Maschinensprache und OHNE einen einzigen Literalpool: jede Adresse
 * wird mit movw/movt im Befehl selbst aufgebaut.  Das ist der Punkt.
 *
 * Die erste Fassung war C.  Der Uebersetzer legt dort die
 * 32-Bit-Konstanten in einen Pool HINTER den Code und laedt sie
 * PC-relativ -- und wo dieser Pool liegt, verschiebt sich mit jeder
 * Aenderung am Programm.  Solange er zufaellig in den kopierten Bytes
 * lag, ging alles gut; nach der Umstellung der Anzeige lag er
 * ausserhalb, der Rumpf las Muell und blieb haengen -- der Aus-Weg
 * endete bei 1,5 mA, bis der Wachhund nach 15 s zurueck setzte.  Ein
 * Fehler, der nur manchmal auftritt und sich beim naechsten Bau wieder
 * versteckt, ist der schlimmste; darum hier gar keine Konstanten, die
 * wandern koennten.
 *
 * Er kehrt nicht zurueck. */
__attribute__((naked, noinline, aligned(4)))
static void schlaf_rumpf(void)
{
    __asm__ volatile(
        "movw r1, #0x00EC\n"   /* SW_STATUS: Startgruende raeumen, */
        "movt r1, #0x400E\n"   /* dann FROM_SLEEP | FROM_SOFT_RESET */
        "ldr  r0, [r1]\n"
        "bic  r0, r0, #0x3B\n"
        "orr  r0, r0, #0xA0\n"
        "str  r0, [r1]\n"
        "movw r1, #0x00F8\n"   /* BOOT_SEL: ISP-Bit aus */
        "movt r1, #0x400E\n"
        "ldr  r0, [r1]\n"
        "bic  r0, r0, #0x01\n"
        "str  r0, [r1]\n"
        "movw r1, #0xED10\n"   /* SCB->SCR: SLEEPDEEP */
        "movt r1, #0xE000\n"
        "ldr  r0, [r1]\n"
        "orr  r0, r0, #0x04\n"
        "str  r0, [r1]\n"
        "movw r1, #0x003C\n"   /* AHB_REMAP: erst das Freigabebit, */
        "movt r1, #0x400E\n"
        "ldr  r0, [r1]\n"
        "orr  r0, r0, #0x20\n"
        "str  r0, [r1]\n"
        "ldr  r0, [r1]\n"   /* dann auf das ROM */
        "bic  r0, r0, #0x0F\n"
        "orr  r0, r0, #0x01\n"
        "str  r0, [r1]\n"
        "wfi\n"   /* gute Nacht */
        "movw r1, #0xED0C\n"   /* kam es zurueck: Neustart (AIRCR) */
        "movt r1, #0xE000\n"
        "movw r0, #0x0001\n"
        "movt r0, #0x05FA\n"
        "str  r0, [r1]\n"
        "1: b 1b\n"
    );
}

#define RUMPF_RAM   0x2000EA00u   /* frei: ueber __ram_end (0x2000E000),
                                   * unter den Variablen des Mask-ROM
                                   * (0x2000F5A0) und neben den Marken */

/* Einen BL-Befehl an "stelle" auf "ziel" umschreiben (Thumb-2, T1). */
static void bl_umbiegen(uint32_t stelle, uint32_t ziel)
{
    int32_t  weg = (int32_t)ziel - (int32_t)(stelle + 4u);
    uint32_t a   = (uint32_t)weg;
    uint32_t s   = (a >> 24) & 1u;
    uint32_t i1  = (a >> 23) & 1u;
    uint32_t i2  = (a >> 22) & 1u;
    uint32_t j1  = (~(i1 ^ s)) & 1u;
    uint32_t j2  = (~(i2 ^ s)) & 1u;

    *(volatile uint16_t *)stelle =
        (uint16_t)(0xF000u | (s << 10) | ((a >> 12) & 0x3FFu));
    *(volatile uint16_t *)(stelle + 2u) =
        (uint16_t)(0xD000u | (j1 << 13) | (j2 << 11) | ((a >> 1) & 0x7FFu));
}

static void board_reboot_sleep_ram(void)
{
    void (*const rom_sleep)(void) = (void (*)(void))(0x000004B0u | 1u);
    const uint32_t von = (uint32_t)(uintptr_t)schlaf_rumpf & ~1u;
    unsigned n;

    /* Rumpf in den Arbeitsspeicher kopieren -- reichlich, damit der
     * Literalpool hinter dem Code mitkommt. */
    for (n = 0; n < 256u; n += 4u) {
        REG32(RUMPF_RAM + n) = REG32(von + n);
    }

    /* Und den letzten Aufruf der ROM-Folge auf ihn umbiegen. */
    bl_umbiegen(0x000004DAu, RUMPF_RAM);

    rom_sleep();          /* kehrt nicht zurueck */
    for (;;) {
    }
}



/* One pass through the stock's deep sleep.  Returns when the chip is
 * awake again; the caller decides whether that was the button. */
static void stock_deep_sleep(void)
{
    void (*const deep)(void) = (void (*)(void))(STOCK_SLEEP_DEEP | 1u);

    /* Interrupts masked, and the routine still wakes: a wfi returns on
     * any enabled NVIC source whether or not PRIMASK lets the handler
     * run, and the mask ROM sets PRIMASK itself on the way out of
     * 0x00106A84.  Masked matters because the flash is unpowered while
     * the sequence runs: a vector taken in the middle of it would
     * fetch its handler out of a flash that is not there.
     *
     * The prologue's hook at 0x2000F8E4 is deliberately not called.  It
     * is the stock application's own notification and reads zero here,
     * and a call through a slot that may hold anything is not worth the
     * fidelity. */
    void (*const bare)(void) = (void (*)(void))(0x00106A84u | 1u);

    __asm__ volatile("cpsid i");
    REG32(SCR_ADDR) = 4u;              /* SLEEPDEEP, as level 3 sets it */
    if (board_sleep_mode & 2147483648u) {
        /* rom_deep's own PMU prologue, which 0x4B0 does not write.
         *
         * Read at 0x00105DFA: PMU+0xEC |= 0xA0, PMU+0xF8 &= ~1,
         * PMU+0x3C |= 0x20 with its low nibble cleared, PMU+0x10 = 0.
         * The ROM writes these on the branch that does not come back, so
         * whether they also deepen the branch that does is a question
         * for the meter. */
        REG32(0x400E00ECu) |= 0xA0u;
        REG32(0x400E00F8u) &= ~1u;
        REG32(0x400E003Cu) |= 0x20u;
        REG32(0x400E003Cu) &= ~0xFu;
        REG32(0x400E0010u) = 0;
    }
    if (!(board_sleep_mode & 536870912u)) {
        /* Watchdog immer aus vor dem Schlaf; Bit 29 schaltet das ab.
         *
         * Das stand hinter dem Schalter, war also ausgeliefert AN:
         * der Watchdog lief durch den Schlaf und hat die Waage von
         * selbst neu gestartet, ohne jeden Tastendruck.  Das
         * Beispiel des Herstellers ruft wdt_enable(0) vor dem
         * Schlaf.  Darunter die alte Begruendung. */
        /* Watchdog off before the sleep.
         *
         * 0x0010B208 in the mask ROM: wait while bit 0 of 0x400E0094 is
         * set, then write a bare zero into the key register at
         * 0x400E00E8.  The retention sleep keeps the watchdog clocked --
         * it ended after about 35 s every time, which is its timeout --
         * while the ordinary deep sleep takes its clock away and lasted
         * minutes.  Nothing is lost by stopping it here: the way out of
         * this sleep is a reset, and the boot arms it again. */
        void (*const wdt_stop)(void) = (void (*)(void))(0x0010B208u | 1u);

        wdt_stop();
    }
    if (board_sleep_mode & 268435456u) {
        /* The retention switch in front of the RAM routine.
         *
         * The C rebuild of 0x4B0 cannot work from flash -- its clk_off(3)
         * takes the flash clock away and the next instruction has
         * nowhere to come from, which is why the stock keeps the whole
         * sequence in RAM (4,07 mA measured for the rebuild).  The
         * retention block itself is only register writes and ROM calls,
         * so it runs from flash; this puts it first and then hands over
         * to the resident routine. */
        void (*const areg_clear)(uint32_t, uint32_t) =
            (void (*)(uint32_t, uint32_t))(0x0010B00Cu | 1u);
        void (*const areg_set)(uint32_t, uint32_t) =
            (void (*)(uint32_t, uint32_t))(0x0010B022u | 1u);
        uint32_t (*const areg_trim)(void) =
            (uint32_t (*)(void))(0x0010B0D8u | 1u);
        uint32_t guard;

        areg_clear(4u, 0x40000u);
        REG32(0x400E0054u) |= areg_trim() | 0x10u;
        REG32(0x400E0000u) |= 0x10000u;
        REG32(0x400E0000u) |= 0x1000000u;
        for (guard = 1000000u; guard && (REG32(0x400E0000u) & 0x1000000u);
             guard--) {
        }
        for (guard = 1000000u; guard && (REG32(0x400E00C0u) & 1u); guard--) {
        }
        areg_set(0u, 8u);
        deep();
    } else if (board_sleep_mode & 134217728u) {
        stock_deep_sleep_c(0u);        /* the rebuild, to check it matches */
    } else if (board_sleep_mode & 67108864u) {
        stock_deep_sleep_c(1u);        /* the rebuild with retention */
    } else if (board_sleep_mode & 4096u) {
        /* Zum Vergleich rom_sleep(3): 9 uA tiefer, aber der
         * Hochlauf danach kriecht -- siehe unten. */
        rom_idle(3u);
    } else if (board_sleep_mode & 1024u) {
        /* sleep_enter(3) im RAM, so wie die Stock-Firmware es ruft --
         * mit ihrem Vorspann (SCR, Melde-Haken) statt unserem. */
        void (*const enter)(uint32_t) =
            (void (*)(uint32_t))(STOCK_SLEEP_ENTER | 1u);

        enter(3u);
    } else if (board_sleep_mode & 2048u) {
        /* sleep_enter(2): die Stufe, die noch nie gemessen wurde.
         *
         * Sie fuehrt nach 0x000002FA statt 0x000004B0 und ist der
         * einzige Kandidat dafuer, wie die Stock-Firmware in 1,4 s
         * zurueckkommt: Stufe 3 endet in beiden Varianten in einem
         * Reset, und der laedt den langsamen ROM-Boot mit seinen
         * 500 ms. */
        void (*const enter)(uint32_t) =
            (void (*)(uint32_t))(STOCK_SLEEP_ENTER | 1u);

        enter(2u);
    } else if (board_sleep_mode & 1u) {
        /* Only the mask ROM's own wfi block: it writes 2 to PMU+0xF0,
         * sleeps, waits for the status field to read 7 again and
         * restores MSP.  Without the clock work around it, to tell the
         * two halves of the sequence apart. */
        bare();
    } else if (board_sleep_mode & 4u) {
        /* Der Weg der Stock-Firmware: rom_sleep(3) bei 0x001063A8.
         *
         * Er kehrt nicht zurueck -- sein Schwanz schreibt
         * AIRCR = 0x05FA0001 --, und genau das ist der Grund, ihn zu
         * nehmen.  In diesem Schlaf verliert das SRAM seine Versorgung
         * (nachgewiesen: nach dem Aufwachen steht dort das
         * Einschaltmuster), also gibt es nichts, wohin 0x000004B0
         * zurueckkehren koennte -- kein Stack, keine Variablen.  Ein
         * echter Tastendruck hat den Chip damit nicht hochgebracht, am
         * Geraet geprueft.  Der Reset ist kein Verlust: der
         * Abschaltweg startet das Abbild ohnehin neu.
         *
         * Tiefer ist er auch: 52,6 gegen 61,4 uA Mittel.  Aber er
         * laesst den Takt auf dem langsamen Oszillator stehen, und der
         * Hochlauf danach kriecht: im ROM-Verzoegerer bei 0x001062F4
         * gemessen, 547.000 Zyklen in 1,2 s, also 0,46 MHz statt 64.
         * Eine Wartezeit im Stock-Boot, die kalt 100 ms dauert, wird so
         * zu 15 Sekunden -- die Waage kommt, aber erst nach 15 s zu
         * sehen.  0x000004B0 stellt die Takte am Ende wieder her, und
         * sein Reset ist dann einer mit schnellem Takt.  Deshalb steht
         * hier wieder deep(). */
        deep();
    } else {
        /* sleep_enter(3) im RAM, genau wie die Stock-Firmware.
         *
         * Sie ruft nicht 0x000004B0 und nicht rom_sleep(3),
         * sondern 0x000003AC mit der Stufe -- und dort steht ein
         * Vorspann, den wir bisher uebersprungen haben: SCR, der
         * Melde-Haken aus 0x2000F8E4 und die Abfrage bei
         * 0x00106564, die erst entscheidet, welcher der beiden
         * Zweige genommen wird.  Beide direkt gerufen enden in
         * einem Reset, nach dem der ROM-Boot mit 0,46 MHz kriecht
         * und seine 500 ms zu 15 s macht; die Stock-Firmware ist
         * nach 1,4 s da.  Dies ist die letzte Variante, die den
         * Unterschied erklaeren kann. */
        void (*const enter)(uint32_t) =
            (void (*)(uint32_t))(STOCK_SLEEP_ENTER | 1u);

        unsigned tiefe = 0xFu;   /* Standard: der ganze Weg der
                                  * Stock-Firmware, 46 uA.  Die
                                  * Stufen 0 bis 5 sind Pruefwege:
                                  * jede einzelne ist teurer (917 uA
                                  * bis 12,9 mA) und setzt am Ende
                                  * genauso zurueck. */

        if (board_sleep_mode & 0x1F00000u) {
            tiefe = (board_sleep_mode >> 20) & 0xFu;
        }
        if (tiefe == 0xFu) {
            /* 0x000004B0: dieselbe Tiefe wie enter(3), aber ohne
             * dessen 82-Hz-Puls -- 45,8 uA Mittel pulsfrei gegen
             * 52,4 uA mit, bei gleichem Median von 43,6 uA. */
            deep();
        } else {
            staged_deep_sleep(tiefe);
        }
    }
    REG32(SCR_ADDR) = 0;
}

/* Switch off the way the stock firmware does.
 *
 * Measured with the Power Profiler: the stock settles at 44 uA when it
 * switches itself off, so the board can do it and anything above that is
 * firmware.  Two things were read out of the running stock to get here:
 *
 *   - it never sets the byte at 0x2000C8F8 that 0x00106594 reads, so
 *     rom_sleep(3) takes its plain path: the preamble gates the clocks
 *     and the wfi is the sleep.  Setting that byte took a retention path
 *     instead and left 4.7 mA on the meter.
 *   - its NVIC has IRQ 11 enabled.  That is the interrupt which used to
 *     park this firmware in Default_Handler for ever, and it is what the
 *     wfi returns from -- without it the chip never comes back.  It is
 *     enabled here, right before sleeping, so a stray one during normal
 *     running is still silenced by the handler.
 *
 * Out of that sleep the ROM resets the chip (AIRCR VECTRESET at
 * 0x00105E84), so this does not return.  Should the ROM decline, the
 * loop below keeps the earlier behaviour: watch the pins at 32 Hz and
 * let the caller restart the image.
 */
/* Bench counters of the sleep loop, readable as long as nothing resets:
 * how often the chip came back, what the pins read and what the four
 * pending-edge registers held when it did. */
volatile uint32_t dbg_wakes, dbg_pend[4], dbg_pend_first[4], dbg_gpio_first;

/* stay != 0: never come back.  The chip then has to be woken by cutting
 * the supply, but nothing resets, so every counter above survives for
 * the debugger to read -- which is the only way to see what a sleep with
 * the debug interface released actually did. */
void board_power_off_ex(uint32_t wake_pins, unsigned stay)
{
    uint32_t guard = 3000000u;
    uint32_t watch = wake_pins;

    dbg_off_state = 1;
    MARK(1);
    /* Let go first: a pin that is already low cannot fall again. */
    while (!(REG32(0x41200000u) & (1u << 29)) && --guard) {
    }
    MARK(2);
    scale_sleep();                     /* the converter alone was 6.6 mA */
    /* The PMU is left to the ROM.
     *
     * Reversed out of the stock: its only path to the wake registers is
     * the table routine at 0x00422304, which calls pmu_wake_set(pin,
     * mode) -- and every table it passes (panel, beeper, keys) uses mode
     * 2, which *disarms*.  The mask of 0xC8000000 seen in the sleeping
     * stock is therefore the ROM's own doing, not the application's.
     * So nothing is armed here: writing those registers ourselves is
     * what the chip kept tripping over. */
    /* The panel's supply, which pin 4 enables when it is low.
     *
     * Cutting it took the waiting state from a bursting 8.9 mA to a
     * steady 2.7 mA.  The signal lines are deliberately left as they
     * are: releasing them floats them into the unpowered panel (19 mA
     * measured) and driving them all low is not free either (5.0 mA). */
    gpio_out(4, 1);
    /* And let the signal lines go.
     *
     * In the polling wait this cost 19 mA -- the pads are still alive
     * there and float into the unpowered panel.  In the ROM's sleep the
     * pads are held by the PMU instead, and releasing them is what took
     * the measurement down to 112 uA.  Different state, opposite answer;
     * both were measured. */
    {
        unsigned i;

        for (i = 0; i < sizeof(panel_pins) / sizeof(panel_pins[0]); i++) {
            gpio_in(panel_pins[i].pin);
        }
    }
    /* Both PWM instances off: backlight (1) and piezo (2).  Their
     * defines live further down with the beeper, so the addresses are
     * written out here. */
    REG32(0x400C010Cu) = 0;
    REG32(0x400C0100u) = 0x80;
    REG32(0x400C014Cu) = 0x80;
    REG32(0x400C020Cu) = 0;
    REG32(0x400C0200u) = 0x80;
    REG32(0x400C024Cu) = 0x80;
    board_wake_on(wake_pins);          /* this is the 112 uA configuration */
    /* Kennung der Einmal-Momentaufnahme loeschen (plat_hs6621.c):
       der erste Hochlauf nach diesem Schlaf soll den Taktzustand
       festhalten, und zwar oberhalb von .bss, wo er einen Reset
       ueberlebt -- ueber SWD ist er sonst nicht lesbar. */
    REG32(0x2000E910u) = 0;
    REG32(0x2000E940u) = 0;   /* dito fuer die fruehe Momentaufnahme */
    /* Dem ROM sagen, wie langsam der Kern nach dem Wecken wirklich ist.
     *
     * Der Verzoegerer des Mask-ROM (0x0010627E) wartet eine ZYKLENZAHL
     * ab, die er aus einer angenommenen Taktrate berechnet:
     *
     *     r6 = 64 MHz          (MISC_CTRL Bit 24 und PMU+0x08 Bit 16)
     *     r7 = CPU_CFG >> 8    Teilerfaktor -- aber NUR wenn CPU_CFG
     *                          Bit 2 (CPU_DIV_SEL) gesetzt ist
     *     r1 = r6 / r7         angenommene Rate
     *     r0 = r1 * Mikrosekunden
     *
     * Die echte Rate ist laut SDK (cpm_get_clock) TOP_CLK /
     * CPU_DIV_COEFF.  Nach dem Wecken ist TOP_CLK der langsame RC, also
     * etwa 0,63 MHz -- der ROM nimmt aber 64 an, weil Bit 2 aus ist.
     * Faktor 100: aus den 120 ms Wartezeit seiner Flash-Initialisierung
     * (0x0010AB80, AB94, ABA2, zweimal gerufen) werden 12 Sekunden.
     *
     * Dass es genau dort liegt, ist gemessen: die Taktregister sind
     * nach einem Tastendruck an der fruehesten erreichbaren Stelle --
     * unmittelbar nach dem ROM-Boot -- Byte fuer Byte dieselben wie
     * nach einem Kaltstart.  Der Verlust liegt also im ROM-Boot selbst,
     * und dort gibt es nur diese Wartezeiten.
     *
     * Also setzen wir vor dem Schlafen CPU_DIV_SEL und einen Faktor von
     * 100: dann rechnet der ROM mit 64/100 = 0,64 MHz und wartet die
     * gemeinte Zeit.  Bit 8 von board_sleep_mode laesst es weg. */
    if (!(board_sleep_mode & 256u)) {
        uint32_t cfg = REG32(0x40001004u);

        cfg &= ~0x0000FF00u;              /* CPU_DIV_COEFF */
        cfg |= (100u << 8) | 0x00000004u; /* Faktor 100, CPU_DIV_SEL */
        REG32(0x40001004u) = cfg;
    }
    /* The ROM's own power-down reaches 112 uA -- measured -- but nothing
     * yet brings the chip back from it.  Its wake wants the PMU and the
     * GPIO block configured together, and even with the stock's exact
     * register values (PMU mask/level 0xC8000000, GPIO 0xC8080400 at
     * 0x41200020..2C, IRQ 11 enabled) the chip either sleeps deaf or
     * wakes the instant it sleeps.  Until that is understood the scale
     * must stay switchable on, so the wait below is what runs: it polls
     * the pins itself and costs about 2.7 mA with everything off.
     */
    /* The pull-ups stay.
     *
     * Clearing them on the panel and beeper pins looked like the way to
     * the stock's 45 uA, but measured it cost 19 mA: without a pull the
     * lines float into the unpowered panel, the same signature as when
     * they were made inputs earlier.  They hold the lines defined. */

    /* The wake enables, and this is what finally woke the chip.
     *
     * These four were taken for status registers at first; writing all
     * ones to them is what made a press bring the scale back -- so they
     * enable, they do not clear.  All thirty-two pins costs current, so
     * only the ones that matter are named: 27, 29, 30 and 31, the set
     * the stock arms plus the pad this firmware reads as the button. */
    /* Write-one-to-clear, verified by reading back: these four hold
     * 0x08000000 after a boot -- a pending edge on pin 27 -- and writing
     * ones zeroes them.  That stale flag is what kept the chip from
     * sleeping quietly; clearing it is what let a press wake it. */
    /* Clear the stale pending edge on pin 27.
     *
     * Write-one-to-clear; after a boot these four hold 0x08000000.  The
     * press that woke the scale came from a build that cleared them, so
     * this is the ingredient the wake needs.  It looked earlier as if
     * clearing cost the deep sleep -- 2.7 mA instead of 112 uA -- but
     * those builds did not yet release the panel's lines, which is what
     * the depth actually hung on.  Two variables, one conclusion too
     * early; this is the pair tested together. */
    REG32(0x41200040u) = 0xFFFFFFFFu;
    REG32(0x41200044u) = 0xFFFFFFFFu;
    REG32(0x41200048u) = 0xFFFFFFFFu;
    REG32(0x4120004Cu) = 0xFFFFFFFFu;

    /* Pins 2 and 3 as the sleeping stock leaves them.
     *
     * Its output register reads 0xECFE9D69 asleep and ours 0xECFE9965;
     * these two are among the three that differ.  Tying both low changed
     * no current and is not safe either: one of them carries the
     * external flash's supply (see board_ext_flash_init), so the stock's
     * own pattern is what belongs here. */
    MARK(3);
    gpio_out(2, 0);
    gpio_out(3, 1);   /* as the sleeping stock has them: 2 low, 3 high */

    /* Pull-ups off the panel's lines.
     *
     * They are released above and the panel has no supply, so a pull-up
     * on them drives current into a dead rail -- about 70 uA a pin,
     * which is the gap between our 112 uA and the stock's 45.
     * 0x1000F80C is exactly the set our field has and the stock's does
     * not: 2, 3 (beeper) and 11, 12, 13, 14, 15, 28 (panel). */
    /* Das Feld absolut setzen, nicht maskieren.
     *
     * Ein VECTRESET -- und damit jedes Aufwachen, denn der Weg zurueck
     * ist ein Neustart -- setzt die PMU nicht zurueck.  Das Pull-up-Feld
     * startet also mit dem Wert, den der letzte Schlaf hinterlassen hat,
     * und ein `&=` darauf nimmt bei jedem Abschalten mehr weg, bis Pads
     * floaten: der Aus-Zustand kam dann bei 2,11 mA heraus und weckte
     * sich nach 15 s selbst, waehrend derselbe Code nach einem kalten
     * Start 61 uA zeigte.  0xEFFF0543 ist, was die laufende
     * Stock-Firmware traegt (0xFFFFFD4F ohne die Panel- und
     * Piepser-Leitungen 0x1000F80C), und was ein kalter Start hier
     * ohnehin ergeben haette. */
    REG32(PMU_PULL_UP) = 0xFFFFFD4Fu & ~0x1000F80Cu;
    /* Not +0xF8: with it the press no longer woke the chip. */


#ifdef BOARD_STOCK_PULLS
    /* Second step towards the stock's 45 uA.
     *
     * Our pull-up field is 0xFFFFFD4F -- nearly every pad -- against the
     * stock's 0xEC020743.  One pull-up on a pad that is held low outside
     * costs about 70 uA at 3.7 V, which is exactly the gap between our
     * 112 uA and its 45.  Switched separately from the wake work so the
     * two cannot be confused with each other. */
    REG32(PMU_PULL_UP) = 0xEC020743u;
    REG32(PMU_PULL_DOWN) = 0;
#endif
#ifdef BOARD_ROM_SLEEP
    REG32(0xE000E280u) = 1u << 11;     /* clear it, then allow it */
    REG32(0xE000E100u) = 1u << 11;
    dbg_off_state = 4;
    /* Mode 3, with the ROM's retention flag set.
     *
     * Read out of the ROM: rom_sleep(3) ends in rom_deep(0, flag), where
     * flag is the byte at 0x2000F5CB, and inside rom_deep that argument
     * gates a whole block -- PMU+0x54 |= 0x10, PMU+0x00 |= 0x10000 and
     * 0x1000000 with two wait loops -- which switches the core onto the
     * retention regulator.  With the flag at zero, as it was, that block
     * never runs, and the sleep costs 88 uA instead of the stock's 45.
     *
     * Setting it does not cost the cold boot: the tail of rom_deep
     * writes AIRCR = 0x05FA0001 either way, so the chip always comes
     * back through the reset vector. */
    /* Mode 3, and this is as deep as this firmware gets: 88 uA.
     *
     * Where the stock's remaining saving lives, read out of the ROM:
     * rom_sleep(3) tests the byte at 0x2000F5C9 and only then walks
     * 0x106C08(3), 0x1065D0(0,3), 0x108550(3), 0x105C2C, 0x105AC8(1)
     * into rom_deep(0, retention_flag) at 0x00105DEC, where that flag
     * gates PMU+0x54 |= 0x10 and PMU+0x00 |= 0x10000 | 0x1000000 with
     * two wait loops: the core moving onto the retention regulator, the
     * state the stock sits in at 45 uA.
     *
     * Five ways in, all measured, none of them reachable from here:
     *   - the flag alone: 88 uA, unchanged, because the branch we take
     *     never reaches rom_deep;
     *   - the gate byte as well: does not sleep at all, 89 mA;
     *   - rom_deep(0, 1) called straight: the same;
     *   - the ROM's three clock calls used on their own in front of our
     *     own wfi: resets the chip (off_state stayed 0 and the registers
     *     read their boot values);
     *   - our own wfi with the pin interrupt armed: ended at once, and
     *     the reason is in the boot state -- the loader arms pin 27, its
     *     condition stays true, and the pending bit returns as fast as
     *     it is cleared.
     *
     * So the last 38 uA sit behind the clock init the full stock
     * performs before it sleeps, not behind a register left unwritten. */
    /* Let go of the debug interface before sleeping.
     *
     * A core with C_DEBUGEN set does not enter the deep state -- the
     * debug logic keeps its clocks -- and a session that merely closed
     * its connection leaves that bit standing.  Every measurement here
     * is triggered over SWD, so without this the chip can only sleep
     * shallowly: a few hundred microamps instead of 88, and awake again
     * within the second.  DHCSR takes the key 0xA05F in its top half. */
    if (!board_keep_debug) {
        REG32(0xE000EDF0u) = 0xA05F0000u;
    }

    /* And down, through the stock's own routine.
     *
     * It returns -- that is the whole point of taking 0x4B0 rather than
     * the mask ROM's rom_sleep(3), which always leaves through an AIRCR
     * reset.  Any wake brings us back here, not only the button, so the
     * pins decide: a pad still high means something else woke us, the
     * edge that did it is cleared and the chip goes down again. */
    /* stay >= 2: no way back at all.
     *
     * Every wake source disarmed, so the chip can only come out of the
     * sleep by losing its supply.  That is the one measurement that says
     * what the sleep itself costs, with nothing left that could cut it
     * short -- and it is how the wake was separated from the depth. */
    if (stay >= 2u) {
        REG32(PMU_WAKE_MASK) = 0;
        REG32(PMU_WAKE_LEVEL) = 0;
    }
    /* Bench variants of the pad state, to see where the rest of the
     * sleep current sits.  Bit 1: the stock's own pull-up field.
     * Bit 2: no pull-ups at all. */
    if (board_sleep_mode & 2u) {
        REG32(PMU_PULL_UP) = 0xEC020743u;
        REG32(PMU_PULL_DOWN) = 0;
    }
    if (board_sleep_mode & 4u) {
        REG32(PMU_PULL_UP) = 0;
        REG32(PMU_PULL_DOWN) = 0;
    }
    /* Bit 3: the external flash without its supply.  Pin 3 carries it --
     * the chip answered its identify again only after the pin came back
     * high -- and the chip reboots out of this sleep, where the stock's
     * own boot sets the pin before anything reads the flash. */
    if (board_sleep_mode & 8u) {
        gpio_out(3, 0);
    }
    if (board_sleep_mode & 16u) {
        gpio_out(2, 1);
    }
    /* The external flash's bus goes free.
     *
     * Pins 20 to 25 carry it (pin_func 0x48 to 0x4D, one contiguous
     * block).  Left driven they cost 16 uA of the sleep -- 111 against
     * 95, measured either way with the meter's zero checked first.  The
     * chip reboots out of this sleep and board_pinmux() puts the bus
     * back before anything reads it.
     *
     * Its supply stays on.  Pin 3 carries that, and cutting it is a
     * different question: on its own it cost 300 uA, and with the bus
     * released as well it saves nothing over this. */
    if (!(board_sleep_mode & 524288u)) {
        /* The external flash's bus: pins 20 to 25 carry it (pin_func
         * 0x48 to 0x4D, one contiguous block).  Releasing them is what
         * cutting its supply needs -- driven inputs on an unpowered chip
         * are what made pin 3 alone cost 300 uA, the same lesson the
         * panel's lines taught. */
        unsigned i;

        for (i = 20u; i <= 25u; i++) {
            gpio_in(i);
        }
        REG32(PMU_PULL_UP) &= ~0x03F00000u;
        if (board_sleep_mode & 65536u) {
            gpio_out(3, 0);            /* bench: its supply off too */
        }
    }
    if (board_sleep_mode & 262144u) {
        /* The knob's two phases.  Both read low at rest -- the encoder
         * shorts them to ground in a detent -- and both carry a pull-up
         * in our field and in the stock's, which is current straight to
         * ground for as long as the chip sleeps. */
        REG32(PMU_PULL_UP) &= ~0x000C0000u;
    }
    /* No pull-up on a pad that is held low out there.
     *
     * This is where the microamps were.  The field this firmware and the
     * stock both carry -- 0xEFFF0543 -- pulls up the knob's two phases,
     * the converter's data line and a dozen more, and every one of those
     * that something outside ties to ground is a resistor from the rail
     * to ground for as long as the chip sleeps.  Reading the input
     * register and dropping the pull-up on exactly those bits took the
     * sleep from 95 uA to 71: the knob alone was 16 of them.
     *
     * Only pads that read low are touched.  A pad that reads high may
     * be high only because of its own pull-up, and clearing that one
     * would leave it floating -- which costs more than it saves (875 uA
     * measured with no pull-ups at all). */
    {
        uint32_t in = REG32(0x41200000u);

        /* Only with a register that says something.
         *
         * Straight after a wake the GPIO block is still clock-gated and
         * every bit reads low; an unguarded &= would then clear every
         * pull-up on the board and leave all pads floating.  That is
         * what it did while this sat inside the sleep call, which runs
         * once per wake: the off state came out at 1.95 mA and woke by
         * itself within 15 s.  It belongs here, before the loop, and it
         * still checks. */
        if (in != 0u && !(board_sleep_mode & 33554432u)) {
            /* Die bewaffneten Pads behalten ihren Pull-up.
             *
             * Sonst entscheidet der Zufall: haelt der Benutzer die
             * Taste beim Abschalten noch, liest Pin 29 low und
             * verliert seinen Pull-up -- ein bewaffnetes Pad, das
             * danach floatet, weckt den Chip in Dauerschleife.  So
             * kam ein Aus-Zustand bei 2,03 mA heraus, direkt nach
             * einem echten Tastendruck, wo dieselbe Firmware sonst
             * 43 uA zeigt. */
            REG32(PMU_PULL_UP) &= in | 0xE8000000u;
        }
    }
    if (board_sleep_mode & 1048576u) {
        /* Die Freigabepins des Wandlers festhalten.
         *
         * scale_init() legt Pin 2 auf 0 und Pin 3 auf 1 -- das ist der
         * eingeschaltete CS1237, den scale_sleep() dann ueber SCLK in
         * den Power-down schickt.  Im Tiefschlaf haelt aber nur das
         * PMU-Feld die Pads, und darin hat weder Pin 2 noch Pin 3 einen
         * Pull: beide floaten, der Wandler sieht undefinierte Pegel. */
        REG32(PMU_PULL_UP) |= 1u << 3;
        REG32(PMU_PULL_DOWN) |= 1u << 2;
    }
    if (board_sleep_mode & 8388608u) {
        /* Dasselbe, nur beide unten: der Wandler ganz abgewaehlt. */
        REG32(PMU_PULL_UP) &= ~((1u << 2) | (1u << 3));
        REG32(PMU_PULL_DOWN) |= (1u << 2) | (1u << 3);
    }
    if (board_sleep_mode & 2097152u) {
        /* And hold the low ones down instead of letting them float: a
         * pad with neither pull is undefined, and an undefined input
         * costs more than a pull-down into the ground it already sits
         * on. */
        uint32_t in = REG32(0x41200000u);

        REG32(PMU_PULL_UP) &= in;
        REG32(PMU_PULL_DOWN) = (REG32(PMU_PULL_DOWN) | ~in)
                               & ~(0xC8000000u | (1u << 29));
    }
    {
        /* Hold the converter's clock high through the sleep.
         *
         * The CS1237 goes into power-down when SCLK stays high and comes
         * straight back out when it does not -- and it samples at 10 Hz
         * by default.  Which is exactly what the meter sees in this
         * sleep: a burst to about 434 uA ten times a second, 2 % of the
         * time, which is the 8 uA between a median of 43.5 and a mean of
         * 51.  scale_sleep() drives pin 9 high, but the deep state hands
         * the pads to the PMU and our pull-up field has no bit for pin
         * 9, so it floats as soon as the core stops. */
        /* Kein Pull-up auf SCLK.
         *
         * Er war gegen das 10-Hz-Takten des CS1237 gedacht -- dessen
         * Power-down haengt daran, dass SCLK oben bleibt, und im
         * Tiefschlaf halten nur die PMU-Pulls die Pads.  Gemessen
         * kostet er 0,93 uA (61,47 gegen 60,54 uA Mittel, je 400 000
         * Rohproben) und bringt nichts: er speist in den Eingang des
         * Wandlers.  Mit Bit 30 laesst er sich zum Vergleich wieder
         * einschalten. */
        if (board_sleep_mode & 128u) {   /* war Bit 30, Bit 7 ist frei */
            REG32(PMU_PULL_UP) |= 1u << 9;
        }
    }
    if (board_sleep_mode & 16777216u) {
        /* Only the pull-up on the light's pad, mux untouched: if the
         * stopped timer leaves the pad driven low, the pull-up fights
         * it. */
        REG32(PMU_PULL_UP) &= ~(1u << 16);
    }
    if (board_sleep_mode & 4194304u) {
        /* The backlight's pin held low.
         *
         * Pin 16 carries the PWM that drives the light (pin_func 0x2F).
         * Stopping the timer leaves the pad where it was, and our field
         * has a pull-up on it, so it rests high -- which is the enable
         * of whatever converter feeds the LEDs.  Muxed back to GPIO and
         * driven low it cannot be. */
        rom_pinmux(16u, 0x1Cu);
        gpio_out(16, 0);
        REG32(PMU_PULL_UP) &= ~(1u << 16);
    }
    /* And the external flash into deep power-down: 0xB9, worth another
     * ten microamps (71 -> 62).  It answers nothing but 0xAB afterwards,
     * which plat_init() sends before anything reads it -- the chip comes
     * out of this sleep through a reset, so that is always the next
     * thing that happens. */
    if (!(board_sleep_mode & 32768u)) {
        ext_flash_cmd(0xB9u);
    }
    if (board_sleep_mode & 8192u) {
        /* The retention regulator's own bit in the analogue bank, in
         * front of the sleep that comes back: 0x0010AFF0(4, 0x80000,
         * 1 << 19) is what the stock writes on its deeper branch, and
         * whether it helps this one is a question the meter answers. */
        void (*const areg_set)(uint32_t, uint32_t, uint32_t) =
            (void (*)(uint32_t, uint32_t, uint32_t))(0x0010AFF0u | 1u);

        areg_set(4u, 0x80000u, 1u << 19);
    }
    /* Dem ROM-Boot die 500-ms-Wartezeit ersparen.
     *
     * Im ROM bei 0x00100250 steht, dass die Wartezeit uebersprungen wird,
     * wenn entweder ein Statuswort in den Bits 7:4 den Wert 0xA weist
     * oder PMU+0xC8 in 0xF8 irgendein Bit gesetzt hat.  Genau diese
     * 500 ms sind es, die der warme Boot mit 0,46 MHz zu 15 Sekunden
     * streckt.  Ob PMU+0xC8 beschreibbar ist und den Schlaf uebersteht,
     * sagt die Messung -- Bit 24 schaltet den Versuch ab. */
    if (!(board_sleep_mode & 16777216u)) {
        REG32(0x400E00C8u) |= 0x08u;
    }
    /* Dem ROM-Boot sein Statuswort unterschieben.
     *
     * Bei 0x00100236 liest das ROM vier Bytes ueber 0x00101F68(0, 0,
     * puffer, 4) und prueft dann, ob die oberen vier Bit des ersten
     * 0xA sind -- nur dann ueberspringt es die 500 ms bei 0x00100262,
     * die den warmen Hochlauf auf 15 s streckt.  Schlaegt der Lesepfad
     * fehl (0x00101F32 vergleicht auf 2 und kehrt sonst mit -0x13
     * zurueck), bleibt der Puffer *unbeschrieben* -- dann entscheidet,
     * was vorher auf dem ROM-Stapel lag.  Dessen Bereich liegt ueber
     * unserem RAM (im Loch gemessen: SP = 0x2000F2C4), also kostet es
     * nichts, ihn mit 0xA0 zu fuellen.  Bit 25 schaltet den Versuch ab. */
    if (!(board_sleep_mode & 33554432u)) {
        uint32_t a;

        for (a = 0x2000F200u; a < 0x2000F380u; a += 4u) {
            REG32(a) = 0xA0A0A0A0u;
        }
    }
    /* PMU+0xF8 = 4, wie es die Stock-Firmware traegt.
     *
     * Im Vergleich der laufenden Firmwares war das die einzige Zeile im
     * Schlafbereich, die abwich: 0x400E00F8 bei uns 0, beim Stock 4 --
     * geschrieben von ihrer PMU-Initialisierung (0x00439E10).  0xF0
     * daneben ist die Schlafstufe, und der Reset-Eintrag der
     * RAM-Vektortabelle (0x00106A7E) prueft genau diese Stufe auf 2, um
     * nach 0x00106A9A zu springen -- dort wird der Takt
     * wiederhergestellt, MSP zurueckgeholt und mit pop {r0-r12, pc} in
     * den Schlafaufruf zurueckgekehrt.  Das ist der Weg, auf dem die
     * Stock-Firmware in 1,4 s zurueck ist, waehrend wir den kalten
     * ROM-Boot mit seinen 500 ms nehmen.  Bit 26 schaltet es ab. */
    if (!(board_sleep_mode & 67108864u)) {
        REG32(0x400E00F8u) = 4u;
    }
    /* Die vier PMU-Register, in denen wir noch vom Stock abweichen.
     *
     * Im Betrieb gegeneinander gelesen: 0x24 bei uns 0x21096F04 gegen
     * 0x21096804, 0x60 ohne Bit 11, 0x64 ohne Bit 26, 0x84 mit 0x30
     * statt 0.  Welches davon dem ROM-Boot sagt, dass er aus dem Schlaf
     * kommt und seine 500 ms sparen kann, sagt die Messung -- Bit 27
     * schaltet den Block ab. */
    if (!(board_sleep_mode & 134217728u)) {
        REG32(0x400E0024u) &= ~0x700u;
        REG32(0x400E0060u) |= 0x800u;
        REG32(0x400E0064u) |= 0x04000000u;
        REG32(0x400E0084u) = 0;
    }
    /* Dem ROM sagen, dass der naechste Start aus dem Schlaf kommt.
     *
     * 0x001001AC ist die Startgrund-Abfrage des ROM-Boots: sind in
     * PMU+0xEC die Bits 6/7 gesetzt oder PMU+0xF8 ungleich null, gibt
     * sie PMU+0xF8 & 1 zurueck und loescht das Bit wieder.  Gesetzt wird
     * es von 0x001001E4 -- und gerufen wird das im ROM genau an einer
     * Stelle, 0x001013C4, unmittelbar vor 0x00105D14, der Schlafroutine,
     * die auch die Stock-Anwendung bei 0x00438C38 ruft.  Die Markierung
     * gehoert also vor den Schlaf; ohne sie haelt der Boot uns fuer
     * einen Kaltstart und wartet seine 500 ms auf den Quarz, was bei
     * knapp 1 MHz 15 Sekunden sind.  Bit 28 schaltet es ab. */
    if (!(board_sleep_mode & 268435456u)) {
        void (*const warm_mark)(void) = (void (*)(void))(0x001001E4u | 1u);

        warm_mark();
    }
    /* Der Weg, der ohne Haengen zurueckkommt: Schlaf mit Neustart beim
     * Wecken.  Bit 13 von board_sleep_mode nimmt ihn heraus und laesst
     * die alten Pfade laufen; Bit 14 haelt dabei die ersten 32 KB des
     * Arbeitsspeichers versorgt, falls sich zeigt, dass der ROM-Boot
     * davon etwas braucht. */
    MARK(4);
    stock_ram_check();
    /* Und jetzt schlafen: die Folge des ROM aus dem Arbeitsspeicher, mit
     * unserem Ende statt co_cpu_suspend.  Muss NACH stock_ram_check()
     * stehen -- das stellt die ROM-Folge im Speicher erst wieder her,
     * und erst danach darf man ihren Aufruf umbiegen.  Bit 13 von
     * board_sleep_mode laesst den alten Weg laufen. */
    if (!(board_sleep_mode & 8192u)) {
        board_reboot_sleep_ram();   /* kehrt nicht zurueck */
    }
    REG32(MARK_BASE + 12u) = dbg_ram_restored;
    dbg_off_state = 5;
    MARK(5);
    for (;;) {
        unsigned i;

        MARK(6);
        stock_deep_sleep();
        MARK(7);
        dbg_off_iter++;
        dbg_wakes++;
        for (i = 0; i < 4u; i++) {
            dbg_pend[i] = REG32(0x41200040u + 4u * i);
        }
        dbg_off_gpio = REG32(0x41200000u);
        REG32(MARK_BASE + 8u) = dbg_off_gpio;
        if (dbg_wakes == 1u) {
            dbg_gpio_first = dbg_off_gpio;
            for (i = 0; i < 4u; i++) {
                dbg_pend_first[i] = dbg_pend[i];
            }
        }
        /* Any wake is the way out, and the pins cannot say otherwise.
         *
         * Two reasons.  The GPIO block comes back from the deep state
         * with its clock still gated, so the whole input register reads
         * zero for a moment -- which once looked like every pad pressed
         * at once.  And the wake is the *rising* edge of pin 29
         * (board_wake_on), so by the time the core runs again the
         * button is already released and the pad reads high: a level
         * test would send the chip straight back to sleep with the user
         * holding a scale that will not come on.
         *
         * So the caller reboots and the scale comes up, exactly as the
         * stock does -- its own deep sleep leaves through a reset.  The
         * armed edges are the button, the knob and pin 27; nothing else
         * has been seen to fire in a quiet ten seconds at 110 uA. */
        if (!stay) {
            dbg_off_wake = 0;
            dbg_off_state = 3;
            /* Interrupts wieder an.
             *
             * stock_deep_sleep() schaltet sie mit cpsid i ab, und bis
             * hierher gab es kein cpsie dazu.  Kehrt der Schlaf zurueck
             * -- was er soll, denn der Reset-Eintrag der RAM-Vektor-
             * tabelle springt in den wfi-Block zurueck --, dann laeuft
             * die Firmware mit maskierten Interrupts weiter: ms_count
             * zaehlt nicht mehr, also wartet jedes plat_delay_ms ewig
             * und die Anzeige ruehrt sich nicht.  Das waren die 20
             * Sekunden zwischen Tastendruck und Bild. */
            __asm__ volatile("cpsie i");
            return;
        }
        REG32(0x41200040u) = 0xFFFFFFFFu;
        REG32(0x41200044u) = 0xFFFFFFFFu;
        REG32(0x41200048u) = 0xFFFFFFFFu;
        REG32(0x4120004Cu) = 0xFFFFFFFFu;
    }
#endif

    REG32(0xE000E014u) = 64000000u / 32u - 1u;   /* SysTick: 32 Hz */
    REG32(0xE000E018u) = 0;
    dbg_off_state = 2;
    for (;;) {
        rom_idle(1u);
        dbg_off_iter++;
        dbg_off_gpio = REG32(0x41200000u);
        if (dbg_off_wake) {
            dbg_off_wake = 0;
            dbg_off_state = 3;
            /* Interrupts wieder an.
             *
             * stock_deep_sleep() schaltet sie mit cpsid i ab, und bis
             * hierher gab es kein cpsie dazu.  Kehrt der Schlaf zurueck
             * -- was er soll, denn der Reset-Eintrag der RAM-Vektor-
             * tabelle springt in den wfi-Block zurueck --, dann laeuft
             * die Firmware mit maskierten Interrupts weiter: ms_count
             * zaehlt nicht mehr, also wartet jedes plat_delay_ms ewig
             * und die Anzeige ruehrt sich nicht.  Das waren die 20
             * Sekunden zwischen Tastendruck und Bild. */
            __asm__ volatile("cpsie i");
            return;
        }
        if ((dbg_off_gpio & watch) != watch) {
            dbg_off_state = 3;
            /* Interrupts wieder an.
             *
             * stock_deep_sleep() schaltet sie mit cpsid i ab, und bis
             * hierher gab es kein cpsie dazu.  Kehrt der Schlaf zurueck
             * -- was er soll, denn der Reset-Eintrag der RAM-Vektor-
             * tabelle springt in den wfi-Block zurueck --, dann laeuft
             * die Firmware mit maskierten Interrupts weiter: ms_count
             * zaehlt nicht mehr, also wartet jedes plat_delay_ms ewig
             * und die Anzeige ruehrt sich nicht.  Das waren die 20
             * Sekunden zwischen Tastendruck und Bild. */
            __asm__ volatile("cpsie i");
            return;
        }
    }
}

/* ---- the beeper ----
 *
 * A piezo on pin 16, pin function 0x2F, driven by PWM instance 2 -- found
 * by watching which pin moved while the stock firmware beeped (10,508
 * edges on pin 16, nothing like it anywhere else) and then reading the
 * stock's own PWM registers back.
 *
 * The stock leaves the instance set to divider 159 and period 99, which
 * off a 64 MHz clock is a 400 kHz counter and a 4 kHz tone -- a piezo's
 * usual resonance.  Keeping that divider and varying only the period
 * covers the whole PC-speaker range (175 Hz to 6.6 kHz) with room to
 * spare, so the tone table below is in counter periods.
 */
#define PWM_BL     0x400C0100u      /* backlight, instance 1 */
#define PWM_CLKGATE 0x40001018u
#define PWM_BEEP   0x400C0200u
#define BEEP_DIV   0x9Fu                /* 64 MHz / 160 = 400 kHz */

/* Bit 0 of +0x00 and +0x4C is the instance switch, which is how the stock
 * starts and stops a beep: it leaves the instance configured and the two
 * registers at 0x80, and sets 0x81 while it sounds.  That bit is also why
 * copying the stock's idle registers gave a silent beeper whose counter at
 * +0x24 never moved, while the backlight next door (0x81) ran. */
static void beep_program(uint32_t period, uint32_t duty);

void board_tone_init(void)
{
    /* Pin 2 and pin 3, not pin 16.
     *
     * Pin 16 turned out to be the backlight: setting its PWM duty to 50
     * made it toggle and 100 made it stop, which is the backlight and
     * nothing else.  The piezo came out of the stock's own code instead
     * (0x00416024): it drives pin 3 low, muxes **pin 2** to function 0x36
     * and starts PWM instance 2, then on the way out puts pin 2 back to
     * GPIO and pin 3 high.  That is exactly the pair of pinmux lines in
     * the boot trace at 1.954 s and 1.961 s, 7 ms apart -- a beep.
     *
     * So the pad is only a PWM output while a tone sounds, which is why
     * no pin was permanently an output for it. */
    /* DISABLED until the beeper's pin is known for certain.
     *
     * Driving pins 2 and 3 here left the external flash unpowered: after a
     * boot with this code the ROM's identify returned 0xFFFFFF and even
     * the host flasher reported the chip as powered down, while a stock
     * boot brought it straight back.  One of the two carries the flash
     * supply, so the beeper does not get to touch them on a guess.
     *
     * The routine at 0x00416024 that this was modelled on does write pin
     * 3 and mux pin 2 to function 0x36 -- but nothing calls it directly,
     * so it was never confirmed to be the beeper at all.  The safe way to
     * find the real one is to watch the stock's own pinmux and direction
     * registers during a beep it makes itself. */
#ifdef BOARD_BEEPER
    rom_gpio_dir((1u << 2) | (1u << 3), -1);
    rom_gpio_write(1u << 3, 0xFFFFFFFFu);   /* idle: the return side high */
    rom_gpio_write(1u << 2, 0);
    REG32(PWM_CLKGATE) = 0;            /* ungate, as the backlight does */
    REG32(PWM_CLKGATE + 4) = 0;
    beep_program(99, 0);
#endif
}

/* Programming the instance, exactly as the stock's own PWM driver does.
 *
 * Taken from sub_43D538 in the stock application, which is where its beep
 * call (sub_416024(hz, ms), e.g. 4000 Hz for 60 ms) ends up.  Two things
 * were missing here while the beeper stayed silent although its counter
 * ran and pin 2 was muxed to function 0x36:
 *
 *   +0x18 must be 0x6868, not 0x6848.  The 0x6848 came from reading the
 *   stock's registers while idle; its driver writes 0x6868 to both +0x18
 *   and +0x1C, and the backlight next door -- the one PWM on this board
 *   that audibly works -- uses 0x6868 as well.
 *
 *   The new settings have to be handed over: write +0x10 = 0, set bit 0
 *   of +0x14, then wait for bit 0 of +0x10 before clearing the counter.
 */
static void beep_program(uint32_t period, uint32_t duty)
{
    uint32_t guard = 100000u;

    REG32(PWM_BEEP + 0x0C) = 0;        /* stop while reconfiguring */
    REG32(PWM_BEEP + 0x00) = 0x80;     /* configured, switched off */
    REG32(PWM_BEEP + 0x18) = 0x6868;
    REG32(PWM_BEEP + 0x1C) = 0x6868;
    REG32(PWM_BEEP + 0x28) = BEEP_DIV;
    REG32(PWM_BEEP + 0x2C) = period - 1u;
    REG32(PWM_BEEP + 0x34) = duty;     /* channel 0 only, as the stock */
    REG32(PWM_BEEP + 0x20) = 0x0001;
    REG32(PWM_BEEP + 0x10) = 0;
    REG32(PWM_BEEP + 0x14) |= 1u;      /* take the new settings */
    while (!(REG32(PWM_BEEP + 0x10) & 1u) && --guard) {
    }
    REG32(PWM_BEEP + 0x24) = 0;        /* counter back to the start */
    REG32(PWM_BEEP + 0x04) = 0;
    REG32(PWM_BEEP + 0x10) = 0;
    REG32(PWM_BEEP + 0x44) = 0x8000;
    REG32(PWM_BEEP + 0x4C) = 0x80;
}

/* period in 400 kHz counts, 0 for silence. */
#define BEEP_PIN_PWM   2u
#define BEEP_PIN_RET   3u
#define BEEP_FUNC_PWM  0x36u           /* what the stock muxes pin 2 to */
#define BEEP_FUNC_GPIO 0x1Cu

void board_tone(uint32_t period, uint32_t duty)
{
#ifndef BOARD_BEEPER
    (void)period; (void)duty;          /* see board_tone_init() */
#else
    if (!period) {
        REG32(PWM_BEEP + 0x34) = 0;
        REG32(PWM_BEEP + 0x14) = 1;
        REG32(PWM_BEEP + 0x00) = 0x80; /* switch the instance off */
        REG32(PWM_BEEP + 0x4C) = 0x80;
        rom_pinmux(BEEP_PIN_PWM, BEEP_FUNC_GPIO);
        rom_gpio_write(1u << BEEP_PIN_PWM, 0);
        rom_gpio_write(1u << BEEP_PIN_RET, 0xFFFFFFFFu);
        return;
    }
    rom_gpio_write(1u << BEEP_PIN_RET, 0);
    REG32(PWM_BEEP + 0x2C) = period - 1u;
    REG32(PWM_BEEP + 0x34) = duty;
    REG32(PWM_BEEP + 0x14) = 1;        /* load the new period */
    REG32(PWM_BEEP + 0x00) = 0x81;     /* and let it run */
    REG32(PWM_BEEP + 0x4C) = 0x81;
    REG32(PWM_BEEP + 0x0C) = 1;
    rom_pinmux(BEEP_PIN_PWM, BEEP_FUNC_PWM);
#endif
}

void board_panel_reset(void)
{
    board_panel_power();
    board_panel_gpio();

    /* The stock routine follows the pad table with these four, then pulses
     * the reset on pin 15. */
    rom_gpio_mode(1u << 11, 2);
    rom_gpio_mode(1u << 12, 2);
    rom_gpio_mode(1u << 13, 2);
    rom_gpio_mode(1u << 14, 2);


    rom_gpio_write(1u << 15, 0xFFFFFFFFu);
    rom_delay_ms(5);
    rom_gpio_write(1u << 15, 0);
    rom_delay_ms(10);
    rom_gpio_write(1u << 15, 0xFFFFFFFFu);
    rom_delay_ms(120);
}

void board_pinmux(void)
{
    unsigned i;
    for (i = 0; i < 32; i++) {
        rom_pinmux(i, pin_func[i]);
    }
}

/* One bare command to a flash chip, through the mask ROM's own
 * descriptor call at 0x0010A2E0 -- the primitive that 0x001091D0 uses to
 * ask for the JEDEC id.  The descriptor is five words: the command in
 * the top byte of the first, an address, the byte 8 at +8, a buffer and
 * a length.  With no data it sends the command and nothing else, which
 * is what 0xB9 (deep power-down) and 0xAB (release) need.
 *
 * The external chip's standby current is the obvious candidate for the
 * microamps this firmware cannot account for in its sleep.
 */
static void ext_flash_cmd(uint32_t cmd)
{
    static uint32_t desc[6] __attribute__((aligned(4)));
    static uint32_t dummy;
    void (*const sfb_cmd)(uint32_t, int, void *) =
        (void (*)(uint32_t, int, void *))(0x0010A2E0u | 1u);

    desc[0] = cmd << 24;
    desc[1] = 0;
    desc[2] = 8u;
    desc[3] = (uint32_t)(uintptr_t)&dummy;
    desc[4] = 0;
    desc[5] = 0;
    sfb_cmd(SFB_EXT_FLASH, 0, desc);
}

void board_ext_flash_release(void)
{
    ext_flash_cmd(0xABu);
}

void board_ext_flash_init(void)
{
    unsigned i;
    for (i = 0; i < sizeof(ext_sfb_regs) / sizeof(ext_sfb_regs[0]); i++) {
        REG32(SFB_EXT_FLASH + ext_sfb_regs[i].off) = ext_sfb_regs[i].val;
    }
    /* And out of deep power-down, in case the sleep left it there: the
     * chip ignores everything but 0xAB until it gets one. */
    ext_flash_cmd(0xABu);
}

/* Backlight: PWM instance 1 (base 0x400C0100), channel 0.  Its duty register
 * is what the stock firmware's lcd_backlight() writes (0x0043A838 ->
 * 0x0043D4E8 -> base + ch*4 + 0x34).  The register values below are the ones
 * the running stock firmware holds; the clock gate at 0x40001018 has to be
 * cleared first or none of the writes stick.
 *   period 100, so level is a percentage.
 */

void board_backlight(unsigned percent)
{
    if (percent > 100u) {
        percent = 100u;
    }
    REG32(PWM_CLKGATE) = 0;            /* ungate */
    REG32(PWM_CLKGATE + 4) = 0;
    REG32(PWM_BL + 0x0C) = 0;          /* stop while reconfiguring */
    REG32(PWM_BL + 0x00) = 0x81;
    REG32(PWM_BL + 0x18) = 0x6868;
    REG32(PWM_BL + 0x1C) = 0x6868;
    REG32(PWM_BL + 0x28) = 0x027F;     /* clock divider */
    REG32(PWM_BL + 0x2C) = 100u - 1u;  /* period */
    REG32(PWM_BL + 0x34) = percent;    /* channel 0 duty */
    REG32(PWM_BL + 0x20) = 0x03;       /* channel 0 enabled */
    REG32(PWM_BL + 0x44) = 0x8000;
    REG32(PWM_BL + 0x4C) = 0x81;
    REG32(PWM_BL + 0x14) = 1;
    REG32(PWM_BL + 0x0C) = 1;          /* run */
}

void board_backlight_level(unsigned percent)
{
    REG32(PWM_BL + 0x34) = percent > 100u ? 100u : percent;
}

uint32_t board_pinmux_word(unsigned pin)
{
    return REG32(PINMUX_BASE + (pin & ~3u));
}

void board_power_off(uint32_t wake_pins)
{
    board_power_off_ex(wake_pins, 0u);
}
