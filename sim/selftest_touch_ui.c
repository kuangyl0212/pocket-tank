/* selftest_touch_ui.c — host gate for common/touch_ui.c, the bare-glass touch
 * semantic core (companion touch parity, plan F1). Plain C, no SDL: the same
 * common engine the ui-state test links, driven through the touch_ui API.
 *
 * The critters the board places on its own are constructed directly in the tank
 * state (the crab's body/coin positions come from tank.c's own geometry); the
 * engine's fish, visitors and feed are exercised through their predicates.
 *
 * The cases mirror the release chain in firmware/main/touch_port_ft3168.c:
 *   1  a surface tap drops three pellets;
 *   2  a card up: a tap on empty glass only closes it (no feed, no burst);
 *   3  a fish registers inside 38 px, misses past it; the press-time snapshot
 *      still registers a fish that swam after the press;
 *   4  a visitor opens its passport card;
 *   5  the crab's raised sand dollar is taken (cr_found +1);
 *   6  snail / urchin / seahorse / shrimp cards open and close;
 *   7  the crab card opens; three quick taps scare it;
 *   8  a tool in hand: a water tap is ignored (DONE first);
 *   9  the GIVE tile opens the GIVE modal;
 *  10  the card auto-dismisses after 10 s;
 *  11  a slow press on the water does nothing (the hold, not a tap).
 *
 * TODO(fixture): the octopus card path (tank_octopus_hit -> RENDER_CARD_OCTOPUS)
 * needs the octopus prototype positioned through a ticking tank; this plain host
 * harness constructs the other critters from direct state. The octopus hit/live
 * path is already covered by the app-build selftests selftest_octokeep and
 * selftest_octofind; the touch_ui core only routes the hit to the card toggle.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

#include "tank.h"
#include "progression.h"
#include "advisor.h"
#include "gift.h"
#include "render.h"
#include "touch_ui.h"

static tank_t T;
static touch_ui_t U;
static gift_book_t G_BOOK;
static int fails;

#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n", (msg)); fails++; } } while (0)

static void fresh(void) {
    memset(&T, 0, sizeof T);
    tank_init(&T, 20261211);
    tank_new_population(&T);
    progression_sd_grant(&T, 500);
    memset(&U, 0, sizeof U);
    touch_ui_init(&U);
    touch_ui_clock(&U, 0.0);
}

static int food_alive(void) {
    int n = 0;
    for (int i = 0; i < MAX_FOOD; i++) if (T.food[i].alive) n++;
    return n;
}

static int tap_at(float x, float y, bool quick, bool still) {
    return touch_ui_tap(&U, &T, x, y, quick, still);
}

/* one home fish parked at a known spot, the rest of the school put away */
static void one_fish_at(float x, float y) {
    T.n_fish = 1;
    T.fish[0].x = x; T.fish[0].y = y;
    T.fish[0].away = false;
}

/* the crab flat on the sand: body and coin centers follow tank.c's own
 * geometry (tank.c:1781 CR_TAP_RADIUS, tank.c:2020 the body middle, the coin
 * 28 px over its feet) */
static void place_crab_flat(void) {
    T.sd_unlocks |= SD_ITEM_CRAB;
    T.cr_x = 200.0f; T.cr_y = 0.0f;
    T.cr_find = 0; T.cr_found = 0; T.cr_taps = 0;
    T.cr_mode = CR_REST; T.cr_cave = -1; T.cr_scurry = false;
}
/* CR_FLOOR_Y is TANK_BOT - 15 (tank.c:1978); the square build's TANK_BOT = TANK_H */
static float crab_body_y(void) { return TANK_H - 15.0f - 10.0f; }
static float crab_coin_y(void) { return TANK_H - 15.0f - 28.0f; }

static void place_snail(void)   { T.sd_unlocks |= SD_ITEM_SNAIL;   tank_snail_place(&T); }
static void place_urchin(void)  { T.sd_unlocks |= SD_ITEM_URCHIN;  tank_urchin_place(&T); }
static void place_seahorse(void){ T.sd_unlocks |= SD_ITEM_SEAHORSE; tank_seahorse_place(&T); }
static void place_shrimp(void)  { T.sd_unlocks |= SD_ITEM_SHRIMP;  tank_shrimp_place(&T, 4); }

static void test_feed_surface(void) {
    fresh();
    int before = food_alive();
    float y = tank_glass_top(120.0f) + 5.0f;
    tap_at(120.0f, y, true, true);
    CHECK(food_alive() == before + 3, "surface tap dropped three pellets");
}

static void test_card_empty_glass_closes(void) {
    fresh();
    one_fish_at(120.0f, 150.0f);
    tap_at(120.0f, 150.0f, true, true);
    CHECK(touch_ui_selected(&U) == 0, "tapping the fish opens its card");
    int before = food_alive();
    tap_at(300.0f, 300.0f, true, true);                 /* empty glass, water far below */
    CHECK(touch_ui_selected(&U) == -1, "empty glass tap dismissed the card");
    CHECK(food_alive() == before, "the empty-glass tap did not feed the tank");
}

static void test_fish_hit_radius_and_snapshot(void) {
    fresh();
    one_fish_at(120.0f, 150.0f);
    tap_at(120.0f, 150.0f, true, true);
    CHECK(touch_ui_selected(&U) == 0, "a tap on the fish opens its card");

    fresh();
    one_fish_at(120.0f, 150.0f);
    tap_at(120.0f + 39.0f, 150.0f, true, true);          /* 39 px: past the 38 px radius */
    CHECK(touch_ui_selected(&U) == -1, "39 px away misses the fish");

    /* the press-time snapshot: the fish swam after the press, the lift lands on
     * where it was when the finger went down (ft3168:1307-1314) */
    fresh();
    one_fish_at(120.0f, 150.0f);
    touch_ui_press_snapshot(&U, &T);
    T.fish[0].x = 200.0f;                                /* it swam off before the lift */
    tap_at(120.0f, 150.0f, true, true);
    CHECK(touch_ui_selected(&U) == 0, "the snapshot position still registers the fish");
}

static void test_visitor_passport(void) {
    fresh();
    T.vis_used[0] = true;
    T.fish[N_FISH_MAX].x = 100.0f; T.fish[N_FISH_MAX].y = 100.0f;
    tap_at(100.0f, 100.0f, true, true);
    CHECK(touch_ui_selected(&U) == N_FISH_MAX, "a visitor opens its passport card");
}

static void test_crab_coin(void) {
    fresh();
    place_crab_flat();
    T.cr_find = 1; T.cr_found = 0;
    tap_at(T.cr_x, crab_coin_y(), true, true);
    CHECK(T.cr_found == 1, "the crab's raised sand dollar was taken (cr_found +1)");
}

static void test_snail_card(void) {
    fresh();
    place_snail();
    tap_at(T.snail_x, T.snail_y, true, true);
    CHECK(touch_ui_selected(&U) == RENDER_CARD_SNAIL, "the snail's card opens");
    tap_at(T.snail_x, T.snail_y, true, true);
    CHECK(touch_ui_selected(&U) == -1, "tapping the snail again closes its card");
}

static void test_urchin_card(void) {
    fresh();
    place_urchin();
    float y = URCHIN_FLOOR_Y + T.urchin_dy;
    tap_at(T.urchin_x, y, true, true);
    CHECK(touch_ui_selected(&U) == RENDER_CARD_URCHIN, "the urchin's card opens");
    tap_at(T.urchin_x, y, true, true);
    CHECK(touch_ui_selected(&U) == -1, "tapping the urchin again closes its card");
}

static void test_seahorse_card(void) {
    fresh();
    place_seahorse();
    tap_at(T.sh_x, T.sh_y, true, true);
    CHECK(touch_ui_selected(&U) == RENDER_CARD_SEAHORSE, "the seahorse's card opens");
    tap_at(T.sh_x, T.sh_y, true, true);
    CHECK(touch_ui_selected(&U) == -1, "tapping the seahorse again closes its card");
}

static void test_shrimp_card(void) {
    fresh();
    place_shrimp();
    tap_at(T.shrimp[0].x, T.shrimp[0].y, true, true);
    CHECK(touch_ui_selected(&U) == RENDER_CARD_SHRIMP, "the shrimp school's card opens");
    /* the second tap counts toward the school's burst; the third clears it
     * (ft3168:1341-1343) */
    tap_at(T.shrimp[0].x, T.shrimp[0].y, true, true);
    CHECK(touch_ui_selected(&U) == RENDER_CARD_SHRIMP, "the second tap keeps the school's card");
    tap_at(T.shrimp[0].x, T.shrimp[0].y, true, true);
    CHECK(touch_ui_selected(&U) == -1, "the third tap closes the school's card");
}

static void test_crab_card_and_scare(void) {
    fresh();
    place_crab_flat();
    tap_at(T.cr_x, crab_body_y(), true, true);
    CHECK(touch_ui_selected(&U) == RENDER_CARD_CRAB, "the crab's card opens");
    tap_at(T.cr_x, crab_body_y(), true, true);
    tap_at(T.cr_x, crab_body_y(), true, true);
    CHECK(T.cr_taps >= 3, "three quick taps on the crab scare it");
    CHECK(T.cr_scurry || T.cr_mode == CR_SHELTER || T.cr_mode == CR_ROOST || T.cr_mode == CR_WALK,
          "the scared crab runs for cover");
}

static void test_tool_inhand_water_ignored(void) {
    fresh();
    T.tool = TOOL_SPONGE;
    int before = food_alive();
    /* deep water, clear of the DONE chip's loose hit rect (render.c:12617) */
    tap_at(220.0f, 250.0f, true, true);
    CHECK(food_alive() == before, "a tool in hand: a water tap drops no pellets");
    CHECK(T.tool == TOOL_SPONGE, "the tool stays in hand (DONE first)");
}

static void test_give_tile_modal(void) {
    fresh();
    memset(&G_BOOK, 0, sizeof G_BOOK);
    gift_attach(&T, &G_BOOK);
    T.door_open[0] = true;
    one_fish_at(120.0f, 150.0f);
    tap_at(120.0f, 150.0f, true, true);
    CHECK(touch_ui_selected(&U) == 0, "the fish card is up for the GIVE tile");
    int gx, gy, gw, gh;
    CHECK(render_tool_tile(&T, 0, RENDER_TOOLS_GIVE, &gx, &gy, &gw, &gh), "the GIVE tile box exists");
    tap_at(gx + gw / 2.0f, gy + gh / 2.0f, true, true);
    CHECK(render_give_modal_step(&T) != RENDER_GM_OFF, "the GIVE tile opened the GIVE modal");
}

static void test_tick_auto_dismiss(void) {
    fresh();
    one_fish_at(120.0f, 150.0f);
    tap_at(120.0f, 150.0f, true, true);
    CHECK(touch_ui_selected(&U) == 0, "the card is up");
    touch_ui_tick(&U, &T, 11.0);                         /* past the 10 s auto-dismiss */
    CHECK(touch_ui_selected(&U) == -1, "the card auto-dismisses after 10 s");
}

static void test_slow_press_water_ignored(void) {
    fresh();
    int before = food_alive();
    float y = tank_glass_top(120.0f) + 5.0f;
    tap_at(120.0f, y, false, true);                     /* a slow press: the hold, not a tap */
    CHECK(food_alive() == before, "a slow press on the water drops no pellets");
}

int selftest_touch_ui(void) {
    fails = 0;
    test_feed_surface();
    test_card_empty_glass_closes();
    test_fish_hit_radius_and_snapshot();
    test_visitor_passport();
    test_crab_coin();
    test_snail_card();
    test_urchin_card();
    test_seahorse_card();
    test_shrimp_card();
    test_crab_card_and_scare();
    test_tool_inhand_water_ignored();
    test_give_tile_modal();
    test_tick_auto_dismiss();
    test_slow_press_water_ignored();
    if (fails) { printf("touch-ui: %d check(s) FAILED\n", fails); return 1; }
    printf("touch-ui: feed, card dismiss, 38 px + snapshot, visitor, crab coin, snail/urchin/"
           "seahorse/shrimp cards, crab scare, tool lock, GIVE modal, 10 s auto-dismiss: all passed\n");
    return 0;
}

/* plain-gcc standalone target (make touch-ui-test): no SDL, no sim main. */
#ifdef TOUCH_UI_STANDALONE_MAIN
int main(void) { return selftest_touch_ui(); }
#endif
