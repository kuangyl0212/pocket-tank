/* companion_ui.c — see companion_ui.h. A thin policy gate: no state, no
 * framework. The page state machines live where they always did (setup.c,
 * progression.c, the touch port); this only decides what the panel draws. */
#include "companion_ui.h"
#include "tank.h"

#if defined(CONFIG_POCKET_TANK_COMPANION_UI) && CONFIG_POCKET_TANK_COMPANION_UI
#define PT_COMPANION_UI 1
#else
#define PT_COMPANION_UI 0
#endif

/* R11: the SuperMini runs the 448x448 square world; the App's native renderer
 * and snapshot decoder are built for the 7600-byte tank_t. A board left on the
 * landscape world would snapshot a 7760-byte tank_t the phone cannot decode.
 * (Guarded to the square build: the other boards keep their own geometry.) */
#ifdef TANK_240SQ
_Static_assert(sizeof(tank_t) == 7600,
               "TANK_240SQ tank_t must be 7600 bytes (the App's snapshot layout)");
#endif

bool companion_ui_enabled(void) {
    return PT_COMPANION_UI != 0;
}

pt_page_t companion_ui_page(void) {
    return PT_PAGE_TANK;
}

bool companion_ui_should_draw_page(pt_page_t page) {
    if (!PT_COMPANION_UI) return true;          /* policy off: the board draws its own pages */
    return page == PT_PAGE_TANK;                /* on: the tank alone on the glass */
}
