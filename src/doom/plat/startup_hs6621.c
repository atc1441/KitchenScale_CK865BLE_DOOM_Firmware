/* Reset and vectors for the DOOM image.
 *
 * Same shape as the menu firmware's startup (src/fw/startup.c): the chip's
 * interrupts are served by the mask ROM's own handlers, which is why those
 * four addresses appear in the table.  This image installs the table with
 * VTOR instead of relying on the stock firmware's, so it does not depend on
 * the stock's data staying intact -- that is what lets it take all of SRAM.
 */
#include <stdint.h>

#include "scale.h"

extern uint32_t __data_start[], __data_end[], __data_load[];
extern uint32_t __bss_start[], __bss_end[];
extern uint32_t __stack_top[];

int main(void);
extern const uint32_t g_vectors[];
void SysTick_Handler(void);
void plat_tick_scan(void);

/* ROM interrupt handlers, same four the stock vector table points at. */
#define ROM_IRQ26 0x0010AC9Du
#define ROM_IRQ27 0x0010AA29u
#define ROM_IRQ33 0x0010A9E9u
#define ROM_IRQ51 0x0010AA31u

__attribute__((naked, section(".text.Reset_Handler")))
void Reset_Handler(void)
{
    __asm__ volatile(
        "ldr r0, =__stack_top\n"
        "mov sp, r0\n"
        "bl  _start_c\n"
        "b   .\n");
}

/* An interrupt nobody serves: silence that source and carry on.
 *
 * It used to loop here for ever, feeding the watchdog.  The stock
 * bootloader leaves interrupts enabled in the NVIC, and they vector
 * through this table the moment VTOR points at it -- so a stray source
 * parked the core in this loop at full speed.  That is what made the
 * scale draw 16 mA while supposedly switched off, and why it stopped
 * answering its button: the millisecond tick still ran (so it looked
 * alive from the debugger), but nothing else did.  Caught in the act
 * with the core halted:
 *
 *     PC   Default_Handler+0xE
 *     xPSR ...01B  -> exception 27, that is IRQ 11
 *
 * Disabling the source and returning keeps the firmware running.  A
 * source that matters would have a handler; one that reaches here is by
 * definition left over from the stock. */
static void Default_Handler(void)
{
    uint32_t n;

    __asm__ volatile("mrs %0, ipsr" : "=r"(n));
    if (n >= 16u && n < 16u + 32u) {
        uint32_t bit = 1u << (n - 16u);

        REG32(0xE000E180u) = bit;      /* NVIC ICER: disable it */
        REG32(0xE000E280u) = bit;      /* NVIC ICPR: and clear it */
        return;
    }

    /* Systemausnahme -- und hier war der Hund begraben.
     *
     * Bisher kehrte dieser Handler auch bei einem HardFault einfach
     * zurueck.  Dann faellt der Kern sofort wieder in denselben Fehler:
     * eine Endlosschleife, die bei 2,5 mA dreht, bis der Wachhund nach
     * 13 s zuruecksetzt -- gemessen genau das, was wie "wacht nach 15 s
     * von alleine auf" aussieht.  Die Markerspur hat es bewiesen: der
     * Aus-Pfad wurde nie betreten (Stufe 0), waehrend die Pruefmarke
     * aus plat_init las.
     *
     * Jetzt wird der Fehler festgehalten: Nummer, Stapelzeiger und die
     * obersten Stapelwoerter, in denen der gestapelte PC steht.  Danach
     * stehenbleiben; der Wachhund holt uns heraus, und die Spur liegt
     * im Speicher ueber __ram_end und uebersteht den Neustart. */
    {
        uint32_t sp, k;

        __asm__ volatile("mrs %0, msp" : "=r"(sp));
        REG32(0x2000E990u) = 0xFA170000u | n;
        REG32(0x2000E994u) = sp;
        REG32(0x2000E998u) = REG32(0xE000ED28u);   /* CFSR */
        REG32(0x2000E99Cu) = REG32(0xE000ED2Cu);   /* HFSR */
        for (k = 0; k < 20u; k++) {
            REG32(0x2000E9A0u + 4u * k) = REG32(sp + 4u * k);
        }
    }
    /* Und dann neu starten, nicht endlos drehen.
     *
     * Stehenbleiben war nur zum Messen richtig.  Im Betrieb ist der
     * Wachhund im Aus-Pfad abgeschaltet, ein Haenger waere also
     * endgueltig -- ein Neustart kostet 1,2 s und die Waage ist wieder
     * da.  Die Spur oben ueberlebt ihn (0x2000E990 liegt ueber
     * __ram_end). */
    REG32(0x400E00ECu) |= 0x00000080u;        /* FROM_SOFT_RESET */
    __asm__ volatile ("dmb" ::: "memory");
    REG32(0xE000ED0Cu) = 0x05FA0001u;         /* AIRCR: Neustart */
    for (;;) {
    }
}

extern uint32_t __stack_bottom[];

void _start_c(void)
{
    uint32_t *s, *d;
    register uint32_t sp __asm__("sp");

    /* Paint the stack so plat_stack_used() can report the high-water mark:
     * guessing at stack depth is how this image spent an afternoon in a
     * reset loop. */
    for (d = __stack_bottom; d < (uint32_t *)(uintptr_t)(sp - 64u); d++) {
        *d = 0xC0DEFACEu;
    }

    for (s = __data_load, d = __data_start; d < __data_end; ) {
        *d++ = *s++;
    }
    for (d = __bss_start; d < __bss_end; ) {
        *d++ = 0;
    }
    REG32(0xE000ED08u) = (uint32_t)(uintptr_t)g_vectors;   /* VTOR */
    main();
    for (;;) {
        wdt_kick();
    }
}

/* Every entry is filled: interrupts the stock firmware left enabled in the
 * NVIC vector through this table the moment VTOR points at it, and an
 * entry left at zero would send the core to address 0.  That cost a
 * reset loop before it was spotted. */
#define D (uint32_t)(uintptr_t)Default_Handler

__attribute__((section(".vectors"), used))
const uint32_t g_vectors[] = {
    (uint32_t)(uintptr_t)__stack_top,
    (uint32_t)(uintptr_t)Reset_Handler,
    D, D,                      /* NMI, HardFault          */
    0, 0, 0, 0, 0, 0, 0,
    D,                         /* SVC                     */
    0, 0,
    D,                         /* PendSV                  */
    (uint32_t)(uintptr_t)SysTick_Handler,
    D, D, D, D, D, D, D, D,   /* 0..7 */
    D, D, D, D, D, D, D, D,   /* 8..15 */
    D, D, D, D, D, D, D, D,   /* 16..23 */
    D, D, ROM_IRQ26, ROM_IRQ27, D, D, D, D,   /* 24..31 */
    D, ROM_IRQ33, D, D, D, D, D, D,   /* 32..39 */
    D, D, D, D, D, D, D, D,   /* 40..47 */
    D, D, D, ROM_IRQ51, D, D, D, D,   /* 48..55 */
    D, D, D, D, D, D, D, D,   /* 56..63 */
};
