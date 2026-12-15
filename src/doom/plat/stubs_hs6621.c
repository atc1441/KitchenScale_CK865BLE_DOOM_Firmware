/* Hardware the scale does not have.
 *
 * The DMC-100 can take a DJI RC-N1 game pad over USB; the scale has no USB
 * host, so the driver is left out and these keep the engine's calls honest.
 */
#include "dmc_dji.h"

void dji_start(void) { }
void dji_stop(void) { }
void dji_tic(void) { }
