/* companion_ui.h — the board-side page policy for the companion build (Task 5).
 *
 * The App owns every page: the setup wizard, the shop, settings, the fish card
 * and the keeper (milestones) page are Compose pixel UI on the phone. The
 * board keeps the simulation, the saves, the economy and the settings state
 * machines; its own panel shows ONLY the tank.
 *
 * This file is a gate, not a framework: it says which page the panel shows
 * and whether a board page may draw. The state machines behind those pages
 * still tick and still save - only their drawing is skipped (main.c).
 *
 * CONFIG_POCKET_TANK_COMPANION_UI (Kconfig.projbuild): on for the SuperMini
 * companion build; off, the board keeps drawing its own pages as before.
 */
#ifndef POCKET_TANK_COMPANION_UI_H
#define POCKET_TANK_COMPANION_UI_H

#include <stdbool.h>

/* The board's own page kinds. PT_PAGE_TANK is the panel's home: the live
 * water. The rest are the surfaces the App owns in the companion build. */
typedef enum {
    PT_PAGE_TANK = 0,
    PT_PAGE_SETUP,        /* the first-run setup flow (welcome, name, family, placement, lab, reveal) */
    PT_PAGE_SHOP,         /* the upgrades / shop page */
    PT_PAGE_SETTINGS,     /* the settings page (brightness, volume, graphics, link) */
    PT_PAGE_CARD,         /* a fish's stats card, the selective-breeding card */
    PT_PAGE_MILESTONES,   /* the keeper / milestones page */
    PT_PAGE_GIVE_MODAL,   /* the GIVE / travel-bowl card modal raised over the tank */
    PT_PAGE_TOOL_CHIP,    /* the held-tool chip on the fish-card surface */
} pt_page_t;

/* True when the companion UI policy is on: the App owns the pages, the panel
 * shows the tank only. False: the board draws its own UI as before. */
bool companion_ui_enabled(void);

/* The page the panel shows under this policy. Always PT_PAGE_TANK: when the
 * policy is on the tank is the only thing on the glass; off, the board's own
 * frame loop decides, and this remains the home page behind its pages.
 * Reserved for the host test for now: no production caller in the frame loop
 * (the loop gates surfaces through companion_ui_should_draw_page instead). */
pt_page_t companion_ui_page(void);

/* Whether the board may draw `page` on its own panel. False for the owned
 * pages when the policy is on; true for the tank, and true for every page
 * when the policy is off. */
bool companion_ui_should_draw_page(pt_page_t page);

#endif
