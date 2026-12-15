/* CS1237 load-cell readout. */
#ifndef SCALE_H
#define SCALE_H
#include <stdint.h>

/* This device's factory calibration, read out of the stock firmware.
 *
 * The stock logs it itself (src/tools/stocklog.py reads its RAM ring):
 *
 *     [MCU] cal ad=521098,53887,80829,3566,0.5g=53
 *     [SW]  get zero 521098 0 0
 *
 * The factory procedure calibrates at three points -- the stock's own
 * strings are "[SS] cal 0g", "cal 2000g" and "cal 5000g" -- and the two
 * stored spans are the steps between them, not absolute readings:
 *
 *     53,887 counts for   0 ->2000 g  = 26.9435 counts/g
 *     80,829 counts for 2000->5000 g  = 26.9430 counts/g
 *
 * The two agree to four digits, which is what makes the reading certain
 * rather than a guess.  (Reading the first span as 500 g instead of 2000
 * made the firmware show a quarter of the true weight.)  Its uncalibrated
 * default is 47,900 (0xBB1C at 0x0041B1F8), so this really is the number
 * measured at the factory for this particular scale.
 *
 * Those counts are the stock's, which are our reading shifted right by 4
 * (it keeps the sample as offset binary: byte 2 plus 0x80, which is why
 * its zero reads 521,098 where ours reads -105,360 -- the same number).
 * A gram is therefore 53887 * 16 / 2000 = 431.1 of our counts, and the
 * converter's full scale is about 19 kg: plenty of headroom above the
 * 5 kg the scale is rated for, as an overload margin should be.
 *
 * The conversion itself is sub_41B4D0, and it is piecewise:
 *
 *     delta = |ad - zero|
 *     delta <= spanA :  w = 40000 * delta / spanA
 *     otherwise      :  w = 40000 + 60000 * (delta - spanA) / spanB
 *
 * So spanA carries 40,000 units and spanB the next 60,000 -- 100,000 in
 * all.  Against the calibration points that makes 40,000 units = 2000 g
 * and 100,000 = 5000 g, hence **20 units to the gram**, a resolution of
 * 0.05 g.  Both segments then give the same 26.94 counts per gram, which
 * is what makes the reading certain.
 */
#define SCALE_SPAN_A      53887u       /* stock counts for the first 2000 g */
#define SCALE_SPAN_B      80829u       /* and for the 3000 g above that */
#define SCALE_UNITS_A     40000u       /* units in the first segment */
#define SCALE_UNITS_B     60000u       /* units in the second */
#define SCALE_UNITS_PER_G 20u          /* 0.05 g per unit */
#define SCALE_STOCK_SHIFT 16u          /* our counts per stock count */

void    scale_init(void);
/* Hold the converter's clock high: it powers down until the next read. */
void    scale_sleep(void);
int     scale_ready(void);
int     scale_read_raw(int32_t *out);
int     scale_read(int32_t *out, uint32_t spins);
void    scale_tare(int32_t raw);
int32_t scale_grams(int32_t raw);
/* Tenths of a gram, which is what the two-segment maths actually gives. */
int32_t scale_decigrams(int32_t raw);

#endif
