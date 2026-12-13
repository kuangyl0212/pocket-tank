/* selftest_companion_ui.c — host test for the PT_COMPANION_UI board-page policy (Task 5).
 *
 * The App owns every page in the companion build; the board's panel shows the
 * tank only. The setup/shop/settings state machines still tick and still save -
 * only their drawing is skipped. This host gate builds the policy twice:
 *
 *   on:  -DCONFIG_POCKET_TANK_COMPANION_UI=1 -> page() == TANK; the setup, shop,
 *        settings, fish-card and keeper (milestones) pages must not draw; the
 *        tank may.
 *   off: (no define) -> the policy gates nothing: every page may draw, as before.
 *
 * Makefile: `make companion-ui-test` builds and runs both configurations.
 */
#include <stdio.h>
#include <stdbool.h>

#include "companion_ui.h"

static int fails;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n", (msg)); fails++; } } while (0)

#if defined(CONFIG_POCKET_TANK_COMPANION_UI) && CONFIG_POCKET_TANK_COMPANION_UI
#define POLICY_ON 1
#else
#define POLICY_ON 0
#endif

int main(void) {
    CHECK(companion_ui_enabled() == POLICY_ON, "enabled() matches the build's CONFIG flag");
    CHECK(companion_ui_page() == PT_PAGE_TANK, "the panel's home page is always the tank");

    const pt_page_t blocked[] = {
        PT_PAGE_SETUP, PT_PAGE_SHOP, PT_PAGE_SETTINGS,
        PT_PAGE_CARD, PT_PAGE_MILESTONES,
        PT_PAGE_GIVE_MODAL, PT_PAGE_TOOL_CHIP,
    };
    for (size_t i = 0; i < sizeof(blocked) / sizeof(blocked[0]); i++) {
#if POLICY_ON
        CHECK(!companion_ui_should_draw_page(blocked[i]), "companion build: a board surface must not draw");
#else
        CHECK(companion_ui_should_draw_page(blocked[i]), "plain build: the board keeps drawing its own pages");
#endif
    }
    CHECK(companion_ui_should_draw_page(PT_PAGE_TANK), "the tank draws in either configuration");

    if (fails) {
        printf("%d check(s) FAILED\n", fails);
        return 1;
    }
    printf("companion-ui policy: %s, all checks passed\n", POLICY_ON ? "ON" : "OFF");
    return 0;
}
