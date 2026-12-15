/* Overlay runtime for a build with no overlays.
 *
 * The DMC-100 has a 101 KB app slot, so the port streams eight code overlays
 * from storage into one RAM window and swaps them as the game moves between
 * the level, the menu, the intermission and so on.  The scale has roughly
 * 680 KB of free internal flash, so every overlay is linked resident here
 * (-DOVL_RESIDENT makes OVL_TABLE emit ordinary arrays) and the loader
 * collapses to a table lookup: nothing is ever copied, nothing can fail.
 *
 * This mirrors what the upstream host build does with PLAT_HOST.
 */
#include <stdint.h>

#include "ovl.h"
#include "platform.h"

uint16_t ovl_loads;
const volatile uint8_t dmc_build_id[20] = "SCALE DOOM RESIDENT";

/* Window sizes are still reported: the engine's plans read them. */
const uint16_t ovl_win[OVL_IDS] = {
#define X(name, win) [OVL_##name] = (win),
    OVL_LIST(X)
#undef X
};

#define X(name, win)                                               \
    extern const ovl_fn ovl_tab_##name[] __attribute__((weak));    \
    extern const uint16_t ovl_cnt_##name __attribute__((weak));
OVL_LIST(X)
#undef X

static const ovl_fn *table_of(int id, unsigned *n)
{
    *n = 0;
    switch (id) {
#define X(name, win)                       \
    case OVL_##name:                       \
        if (!ovl_tab_##name) {             \
            return 0;                      \
        }                                  \
        *n = ovl_cnt_##name;               \
        return ovl_tab_##name;
        OVL_LIST(X)
#undef X
    default:
        break;
    }
    return 0;
}

int ovl_load(int id)
{
    unsigned n;

    return table_of(id, &n) ? OVL_OK : OVL_ENOENT;
}

ovl_fn ovl_entry(int id, int idx)
{
    unsigned n;
    const ovl_fn *t = table_of(id, &n);

    if (!t) {
        plat_panic("overlay missing");
    }
    if (idx < 0 || (unsigned)idx >= n || !t[idx]) {
        plat_panic("overlay entry missing");
    }
    return t[idx];
}

/* Everything is always resident, so there is no window to invalidate and no
 * single "current" overlay. */
int ovl_resident(void)
{
    return 0;
}

void ovl_invalidate(void)
{
}

void ovl_set_fail_hook(ovl_fail_fn *fn)
{
    (void)fn;
}

int32_t ovl_file_size(void)
{
    return 0;
}

void ovl_file_read(uint32_t off, void *dst, uint32_t n)
{
    (void)off; (void)dst; (void)n;
    plat_panic("no overlay file");
}
