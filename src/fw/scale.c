/* Load-cell readout: Chipsea CS1237 24-bit ADC, bit-banged.
 *
 * Pin assignment comes from the stock boot trace (src/tools/trace_gpio.py):
 * pin 9 is made an output at 0x0041895C, pin 10 is switched between input
 * and output around a burst of toggling from 0x004393F2 / 0x00439416 /
 * 0x00439498.  That is the CS1237 pattern -- SCLK out, DRDY/DOUT shared --
 * so pin 9 is the clock and pin 10 the data line.
 *
 * Protocol: DOUT low means a conversion is ready; 24 clock pulses shift the
 * reading out MSB first, three more return the chip to its idle state.
 */
#include "hs6621.h"
#include "scale.h"

#define PIN_SCLK 9
#define PIN_DOUT 10

/* The part is specified to 1 MHz on SCLK and we are far below that, but the
 * line still needs time to settle after each edge. */
static void tick(void)
{
    volatile unsigned i;

    for (i = 0; i < 12u; i++) {
    }
}

static void sclk(unsigned level)
{
    REG32(GPIO_BIT(PIN_SCLK)) = level ? 0xFFFFFFFFu : 0u;
    tick();
}

static unsigned dout(void)
{
    return (REG32(GPIO_IN) >> PIN_DOUT) & 1u;
}

/* The stock drives two more pins around the converter -- pin 2 low and
 * pin 3 high (boot trace, both set from 0x00416152).  Without them our
 * DOUT line just floats high and the chip never reports a conversion. */
#define PIN_EN_LOW  2
#define PIN_EN_HIGH 3

/* Send the converter to sleep.
 *
 * The CS1237 powers down when its clock is held high for more than
 * 100 us, and wakes on the next low.  It converts continuously
 * otherwise, which the bench meter put at 6.6 mA -- more than half of
 * what the scale drew while supposedly switched off. */
void scale_sleep(void)
{
    sclk(1);
}

void scale_init(void)
{
    gpio_out(PIN_EN_LOW, 0);
    gpio_out(PIN_EN_HIGH, 1);
    gpio_out(PIN_SCLK, 0);
    gpio_in(PIN_DOUT);
}

int scale_ready(void)
{
    return !dout();
}

int scale_read_raw(int32_t *out)
{
    uint32_t v = 0;
    unsigned i;

    gpio_in(PIN_DOUT);
    if (dout()) {
        return 0;                   /* conversion still running */
    }
    for (i = 0; i < 24u; i++) {
        sclk(1);
        sclk(0);
        v = (v << 1) | dout();
    }
    for (i = 0; i < 3u; i++) {      /* close the frame */
        sclk(1);
        sclk(0);
    }
    if (v & 0x800000u) {            /* sign-extend the 24-bit result */
        v |= 0xFF000000u;
    }
    *out = (int32_t)v;
    return 1;
}

/* Wait briefly for a conversion rather than returning "not ready" on the
 * first look: at 10 samples a second a caller would almost always miss. */
int scale_read(int32_t *out, uint32_t spins)
{
    while (spins--) {
        if (scale_read_raw(out)) {
            return 1;
        }
        wdt_kick();
    }
    return 0;
}

/* Counts to grams, with the scale's own factory calibration (scale.h).
 *
 * In 64 bit because the product overflows otherwise: five kilograms is
 * 8.6 million counts and multiplying that by 500 passes two billion. */
static int32_t zero_offset;

void scale_tare(int32_t raw)
{
    zero_offset = raw;
}

/* The stock's own two-segment conversion (sub_41B4D0), in tenths of a
 * gram.  Its spans are in the stock's counts, so ours are scaled by 16.
 *
 * raw - zero: load raises the converter's reading.  An earlier reading
 * of the bench data had this the other way round -- the measurement that
 * suggested it caught a weight being taken *off*, not put on. */
int32_t scale_decigrams(int32_t raw)
{
    int64_t delta = (int64_t)raw - (int64_t)zero_offset;
    int64_t span_a = (int64_t)SCALE_SPAN_A * SCALE_STOCK_SHIFT;
    int64_t span_b = (int64_t)SCALE_SPAN_B * SCALE_STOCK_SHIFT;
    int64_t units;
    int sign = 1;

    if (delta < 0) {                   /* below the tare: report it */
        delta = -delta;
        sign = -1;
    }
    if (delta <= span_a) {
        units = (int64_t)SCALE_UNITS_A * delta / span_a;
    } else {
        units = (int64_t)SCALE_UNITS_A
              + (int64_t)SCALE_UNITS_B * (delta - span_a) / span_b;
    }
    /* units are twentieths of a gram, so tenths are units / 2 */
    return (int32_t)(sign * units * 10 / (int64_t)SCALE_UNITS_PER_G);
}

int32_t scale_grams(int32_t raw)
{
    return scale_decigrams(raw) / 10;
}
