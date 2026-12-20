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
 * The octopus body hit is placed directly through tank_octopus_place (no ticking
 * engine needed); octopus find / collect / live are covered by selftest_octokeep
 * and selftest_octofind.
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

/* A card up owns the glass: every lift on the empty glass is the dismissal,
 * including a slow one. The phone sends a 400 ms press as `ui release`, not
 * `ui tap`, so gating the dismissal on the 350 ms tap window would make the
 * card undismissable by hand - the 10 s timer would be the only way out. */
static void test_card_slow_press_closes(void) {
    fresh();
    one_fish_at(120.0f, 150.0f);
    tap_at(120.0f, 150.0f, true, true);
    CHECK(touch_ui_selected(&U) == 0, "slow dismiss: the card is up");
    int before = food_alive();
    tap_at(300.0f, 300.0f, false, true);                /* quick=false: a slow still lift */
    CHECK(touch_ui_selected(&U) == -1, "slow dismiss: a slow still lift closes the card");
    CHECK(food_alive() == before, "slow dismiss: it did not feed the tank");

    /* the bare glass keeps its own meaning: a slow press there is the hold */
    fresh();
    one_fish_at(120.0f, 150.0f);
    tap_at(120.0f, 300.0f, false, true);
    CHECK(touch_ui_selected(&U) == -1, "slow dismiss: bare glass still opens nothing");
    CHECK(T.tool == TOOL_HAND, "slow dismiss: bare glass still picks up no tool");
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
    one_fish_at(120.0f, 150.0f);
    tap_at(120.0f, 150.0f, true, true);                          /* open the fish card */
    CHECK(touch_ui_selected(&U) == 0, "fish card up");
    T.tool = TOOL_SPONGE;
    int before = food_alive();
    /* deep water, clear of the DONE chip's loose hit rect (render.c:12617) */
    tap_at(220.0f, 250.0f, true, true);
    CHECK(food_alive() == before, "a tool in hand: a water tap drops no pellets");
    CHECK(T.tool == TOOL_SPONGE, "the tool stays in hand (DONE first)");
    CHECK(touch_ui_selected(&U) == -1, "the ignored press drops the card (ft3168:1176)");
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

/* ---- synthetic finger: press / drag / release flow ---- */

/* press at (px,py), advance the core clock to hold_s, release at (ex,ey). A fresh
 * clock baseline first: the press stamp must not borrow the previous gesture's
 * leftover now (otherwise the elapsed measures the gap between two gestures). */
static int finger_flow(float px, float py, float ex, float ey, double hold_s) {
    touch_ui_clock(&U, 0.0);
    touch_ui_begin(&U, &T, px, py);
    touch_ui_clock(&U, hold_s);
    return touch_ui_end(&U, &T, ex, ey);
}

static void test_finger_lifecycle(void) {
    fresh();
    CHECK(!touch_ui_finger_down(&U), "no finger down initially");
    touch_ui_begin(&U, &T, 120.0f, 150.0f);
    CHECK(touch_ui_finger_down(&U), "the finger is down after begin");
    float fx, fy; touch_ui_finger_pos(&U, &fx, &fy);
    CHECK(fx == 120.0f && fy == 150.0f, "the finger reports its press point");
    touch_ui_move(&U, &T, 130.0f, 150.0f);
    touch_ui_finger_pos(&U, &fx, &fy);
    CHECK(fx == 130.0f && fy == 150.0f, "move updates the finger position");
    CHECK(T.drag_active, "the frame streams the drag to the engine");
    touch_ui_end(&U, &T, 130.0f, 150.0f);
    CHECK(!touch_ui_finger_down(&U), "the finger is gone after release");
}

static void test_hold_calm_boundaries(void) {
    fresh();
    touch_ui_begin(&U, &T, 120.0f, 150.0f);
    touch_ui_clock(&U, 0.299);
    touch_ui_move(&U, &T, 120.0f, 151.0f);
    CHECK(!T.hold_active, "299 ms: no calm hold");
    fresh();
    touch_ui_begin(&U, &T, 120.0f, 150.0f);
    touch_ui_clock(&U, 0.301);
    touch_ui_move(&U, &T, 120.0f, 179.0f);
    CHECK(T.hold_active, "301 ms, 29 px down: the calm hold fires");
    fresh();
    touch_ui_begin(&U, &T, 120.0f, 150.0f);
    touch_ui_clock(&U, 0.301);
    touch_ui_move(&U, &T, 120.0f, 180.0f);
    CHECK(!T.hold_active, "301 ms, 30 px down: past the vertical still gate, no hold");
}

static void test_decor_hold_boundaries(void) {
    fresh();
    T.sd_unlocks |= SD_ITEM_CASTLE;
    tank_decor_set(&T, 2, 120.0f, DECOR_Z_FRONT);
    CHECK(tank_decor_hit(&T, 120.0f, 430.0f) >= 0, "the castle is under the finger");
    int r = finger_flow(120.0f, 430.0f, 122.0f, 431.0f, 0.699);
    CHECK(r != TOUCH_UI_DECOR_HOLD, "699 ms: no decor long-press");
    r = finger_flow(120.0f, 430.0f, 122.0f, 431.0f, 0.701);
    CHECK(r == TOUCH_UI_DECOR_HOLD, "701 ms, 23 px: the decor long-press classified");
    fresh();
    T.sd_unlocks |= SD_ITEM_CASTLE;
    tank_decor_set(&T, 2, 120.0f, DECOR_Z_FRONT);
    r = finger_flow(120.0f, 430.0f, 144.0f, 430.0f, 0.701);   /* 24 px sideways */
    CHECK(r != TOUCH_UI_DECOR_HOLD, "701 ms, 24 px: no decor long-press");
}

static void test_feed_drag_boundaries(void) {
    const float top = tank_glass_top(120.0f);
    fresh();
    int b = food_alive();
    finger_flow(120.0f, top + 10.0f, 120.0f, top + 49.0f, 0.1);   /* dy 39 */
    CHECK(food_alive() == b, "a 39 px pull-down does not feed");
    fresh();
    b = food_alive();
    finger_flow(120.0f, top + 10.0f, 120.0f, top + 50.0f, 0.1);   /* dy 40 */
    CHECK(food_alive() == b + 3, "a 40 px pull-down feeds three pellets");
    fresh();
    b = food_alive();
    finger_flow(120.0f, top + 60.0f, 120.0f, top + 100.0f, 0.1);  /* 60 px off the surface */
    CHECK(food_alive() == b, "starting 60 px off the surface does not feed");
}

static void test_card_owns_glass(void) {
    const float top300 = tank_glass_top(300.0f);
    const float top120 = tank_glass_top(120.0f);
    fresh();
    one_fish_at(120.0f, 150.0f);
    tap_at(120.0f, 150.0f, true, true);
    CHECK(touch_ui_selected(&U) == 0, "牌已开");
    int b = food_alive();
    tap_at(300.0f, top300 + 5.0f, true, true);           /* 水面，离卡远 */
    CHECK(food_alive() == b, "卡开着时点水面不掉子");
    CHECK(touch_ui_selected(&U) == -1, "那一下关的是卡");

    fresh();
    one_fish_at(120.0f, 150.0f);
    tap_at(120.0f, 150.0f, true, true);
    CHECK(touch_ui_selected(&U) == 0, "牌又开了");
    b = food_alive();
    int r = finger_flow(120.0f, top120 + 10.0f, 120.0f, top120 + 55.0f, 0.1);
    CHECK(r != TOUCH_UI_FEED, "卡开着时下拉被吞");
    CHECK(food_alive() == b, "卡开着时下拉不掉子");
    CHECK(touch_ui_selected(&U) == 0, "卡没被这一下滑走");
}

static void test_card_switch_and_next(void) {
    fresh();
    T.n_fish = 2;
    T.fish[0].x = 250.0f; T.fish[0].y = 150.0f; T.fish[0].away = false;
    T.fish[1].x = 350.0f; T.fish[1].y = 150.0f; T.fish[1].away = false;
    int b = food_alive();
    tap_at(250.0f, 150.0f, true, true);
    CHECK(touch_ui_selected(&U) == 0, "第一条鱼的卡开了");
    tap_at(350.0f, 150.0f, true, true);
    CHECK(touch_ui_selected(&U) == 1, "点另一条鱼换卡");

    const float nx = (float)(RENDER_NEXT_X + RENDER_NEXT_W / 2);
    const float ny = (float)(RENDER_NEXT_Y + RENDER_NEXT_H / 2);
    CHECK(render_next_hit(nx, ny), "箭头就在命中框中心");
    tap_at(nx, ny, true, true);
    CHECK(touch_ui_selected(&U) == 0, "NEXT 箭头切到下一条");
    tap_at(nx, ny, true, true);
    CHECK(touch_ui_selected(&U) == 1, "到头绕回第一条");
    CHECK(food_alive() == b, "换卡和箭头都不掉子");
}

static void test_slide_lift_no_card(void) {
    fresh();
    one_fish_at(120.0f, 150.0f);
    int r = finger_flow(100.0f, 150.0f, 130.0f, 150.0f, 0.1);   /* 30 px sideways: not still */
    CHECK(r == TOUCH_UI_NONE, "a sliding lift answers no fish card");
    CHECK(touch_ui_selected(&U) == -1, "the sliding lift did not open a card");
}

static void test_slide_lift_no_tool(void) {
    fresh();
    one_fish_at(120.0f, 150.0f);
    tap_at(120.0f, 150.0f, true, true);                          /* the fish card up */
    CHECK(touch_ui_selected(&U) == 0, "the fish card is up");
    float tx = -1.0f, ty = -1.0f;
    for (float y = 0.0f; y < TANK_H; y += 6.0f)
        for (float x = 0.0f; x < TANK_W; x += 6.0f)
            if (render_tools_hit(&T, 0, x, y) == TOOL_SPONGE) { tx = x; ty = y; break; }
    CHECK(tx > 0.0f, "found the sponge tile in the toolbar");
    int r = finger_flow(tx, ty, tx + 30.0f, ty, 0.1);           /* slide off the tile: not still */
    CHECK(r == TOUCH_UI_NONE, "a sliding lift answers no toolbar tool");
    CHECK(T.tool == TOOL_HAND, "the sliding lift did not pick up a tool");
    CHECK(touch_ui_selected(&U) == 0, "the card stays up");
}

static void test_slide_lift_still_feeds(void) {
    fresh();
    const float top = tank_glass_top(120.0f);
    int r = finger_flow(120.0f, top + 10.0f, 120.0f, top + 55.0f, 0.1);
    CHECK(r == TOUCH_UI_FEED, "a sliding pull-down still feeds the tank");
}

static void test_knock_bypasses(void) {
    fresh();
    T.vis_used[0] = true;
    T.fish[N_FISH_MAX].x = 100.0f; T.fish[N_FISH_MAX].y = 100.0f;
    touch_ui_knock(&U, &T, 100.0f, 100.0f);
    CHECK(touch_ui_selected(&U) == -1, "the knock never opens a visitor card");
}

static void test_octopus_body_card(void) {
    fresh();
    T.sd_unlocks |= SD_ITEM_OCTOPUS;
    tank_octopus_place(&T);
    float hx = 0.0f, hy = OCTO_FLOOR_Y;
    for (float x = OCTO_XLO; x <= OCTO_XHI; x += 10.0f)
        if (tank_octopus_hit(&T, x, hy)) { hx = x; break; }
    CHECK(hx > 0.0f, "found the octopus body");
    tap_at(hx, hy, true, true);
    CHECK(touch_ui_selected(&U) == RENDER_CARD_OCTOPUS, "the octopus body opens its card");
    tap_at(hx, hy, true, true);
    CHECK(touch_ui_selected(&U) == -1, "tapping the octopus again closes its card");
}

static void test_chip_done_no_card(void) {
    fresh();
    T.tool = TOOL_SPONGE;
    /* a point inside the chip's loose hit rect (render.c:12617) */
    CHECK(render_tool_chip_hit(&T, 5.0f, 5.0f), "the chip hit test covers the top-left");
    int r = touch_ui_card_button(&U, &T, 5.0f, 5.0f);
    CHECK(r == TOUCH_UI_TOOL, "the chip DONE puts the tool back");
    CHECK(T.tool == TOOL_HAND, "bare hands again");
}

/* ---- SELECTIVE BREEDING: the breeding tool answers the glass (Bug 4) ---- */

/* the synthetic-finger clock, advanced per gesture so the breed card's 0.2 s
 * opening-tap W window never spends the next tap's press. */
static double g_breed_clock = 1.0;

/* one quick press + release at (x,y) through the common core; the tank clock
 * advances monotonically between gestures. */
static int breed_tap(float x, float y) {
    g_breed_clock += 0.5;
    T.clock = g_breed_clock;
    touch_ui_clock(&U, g_breed_clock);
    touch_ui_begin(&U, &T, x, y);
    g_breed_clock += 0.05;
    T.clock = g_breed_clock;
    touch_ui_clock(&U, g_breed_clock);
    return touch_ui_end(&U, &T, x, y);
}

static void two_fish_breed_setup(void) {
    fresh();
    T.n_fish = 2;
    T.fish[0].x = 100.0f; T.fish[0].y = 150.0f; T.fish[0].away = false; T.fish[0].born_away = false;
    T.fish[0].uid = 101; T.fish[0].stage = STAGE_ADULT;
    T.fish[1].x = 220.0f; T.fish[1].y = 150.0f; T.fish[1].away = false; T.fish[1].born_away = false;
    T.fish[1].uid = 102; T.fish[1].stage = STAGE_ADULT;
    T.sd_unlocks |= SD_ITEM_BREED;
    T.sd_balance = 100;
    progression_newborn_done(&T);
    render_breed_close();
}

static void test_breed_tool_flow(void) {
    int r;
    /* 1. bare hand: tapping the fish opens its card (existing behavior unchanged) */
    two_fish_breed_setup();
    r = breed_tap(100.0f, 150.0f);
    CHECK(touch_ui_selected(&U) == 0, "bare hand: tapping the fish opens its card");

    /* 2. pick the breeding tool up from the card's toolbox tile */
    int tx, ty, tw, th;
    CHECK(render_tool_tile(&T, 0, TOOL_BREED, &tx, &ty, &tw, &th), "the breed tool tile box exists");
    r = breed_tap(tx + tw / 2.0f, ty + th / 2.0f);
    CHECK(r == TOUCH_UI_TOOL, "the tool tile picks up the breeding tool");
    CHECK(T.tool == TOOL_BREED, "the breeding tool is in hand");
    CHECK(touch_ui_last_tool(&U) == TOOL_BREED, "last tool is the breeding tool");
    CHECK(touch_ui_selected(&U) == -1, "the card closed on tool pickup");

    /* 3. tap the first fish: marked only, no PAIR card, no pair set */
    r = breed_tap(100.0f, 150.0f);
    CHECK(r == TOUCH_UI_BREED, "breeding tool: tapping the first fish marks it");
    CHECK(touch_ui_selected(&U) == -1, "breeding tool: no card selected while marking");
    CHECK(!render_breed_card_up(), "first fish marked: the PAIR card is not up");
    CHECK(!T.breed_a && !T.breed_b, "marking a fish sets no pair yet");
    breed_tap(100.0f, 150.0f);                 /* tap the same fish again: unmark */
    breed_tap(100.0f, 150.0f);                 /* tap it again: marked back */

    /* 4. tap the second fish: the PAIR card opens */
    r = breed_tap(220.0f, 150.0f);
    CHECK(r == TOUCH_UI_BREED, "breeding tool: tapping the second fish opens the PAIR card");
    CHECK(render_breed_card_up(), "the PAIR card is up");

    /* 5. PAIR them: the pair is set, 50 paid; PAIR again = UNPAIR, refunded, tool back */
    const int CX = (TANK_W - 336) / 2, CY = (TANK_H - 268) / 2;
    const int BY = CY + 268 - 12 - 17;
    const int PX = CX + 12 + 75, RX = CX + 336 - 12 - 75;
    r = breed_tap((float)PX, (float)BY);
    CHECK(r == TOUCH_UI_BREED, "PAIR answers");
    CHECK(T.breed_a == T.fish[0].uid && T.breed_b == T.fish[1].uid, "the pair is set");
    CHECK(T.sd_balance == 50, "pairing paid 50");
    CHECK(render_breed_card_up(), "the card stays up after pairing");
    CHECK(T.tool == TOOL_BREED, "the tool stays in hand after pairing");

    r = breed_tap((float)PX, (float)BY);       /* UNPAIR */
    CHECK(r == TOUCH_UI_BREED, "UNPAIR answers");
    CHECK(!T.breed_a && !T.breed_b, "UNPAIR clears the pair");
    CHECK(T.sd_balance == 100, "the pair price was refunded");
    CHECK(T.tool == TOOL_HAND, "UNPAIR puts the tool back in the box");
    CHECK(!render_breed_card_up(), "the card closed");

    /* 6. short of coins: the PAIR is refused, the tool stays in hand; CANCEL backs out */
    T.sd_balance = 10;
    T.tool = TOOL_BREED;
    render_breed_tool_up(&T);
    breed_tap(100.0f, 150.0f);
    breed_tap(220.0f, 150.0f);
    r = breed_tap((float)PX, (float)BY);       /* PAIR refused */
    CHECK(r == TOUCH_UI_BREED, "refused PAIR still answers");
    CHECK(!T.breed_a && !T.breed_b, "short of coins: no pair set");
    CHECK(T.sd_balance == 10, "the balance is untouched");
    CHECK(T.tool == TOOL_BREED, "the tool stays in hand on refusal");
    r = breed_tap((float)RX, (float)BY);       /* CANCEL */
    CHECK(T.tool == TOOL_HAND, "CANCEL puts the tool back");
    CHECK(!render_breed_card_up(), "CANCEL closes the card");

    /* 7. a visitor visiting: the tap is refused as a mate, the tool stays in hand */
    T.tool = TOOL_BREED;
    render_breed_tool_up(&T);
    T.vis_used[0] = true;
    T.fish[N_FISH_MAX].x = 160.0f; T.fish[N_FISH_MAX].y = 250.0f;
    r = breed_tap(160.0f, 250.0f);
    CHECK(r == TOUCH_UI_BREED, "a visitor tap answers");
    CHECK(!T.breed_a, "a visitor marks no fish");
    CHECK(T.tool == TOOL_BREED, "the tool stays in hand beside a visitor");

    /* 8. the tool chip's DONE: back to bare hands through the breed flow */
    CHECK(render_tool_chip_hit(&T, 5.0f, 5.0f), "the chip hit test covers the top-left");
    r = breed_tap(5.0f, 5.0f);
    CHECK(r == TOUCH_UI_BREED, "the chip DONE answers through the breed flow");
    CHECK(T.tool == TOOL_HAND, "the chip DONE puts the tool back");
    CHECK(touch_ui_last_tool(&U) == TOOL_HAND, "last tool is bare hand");

    /* 9. bare hand once more: tapping the fish opens its card */
    r = breed_tap(100.0f, 150.0f);
    CHECK(touch_ui_selected(&U) == 0, "bare hand again: tapping the fish opens its card");
}

/* THE TOUCH RULE W window: the opening tap's double within 0.2 s is spent,
 * no matter how fast the keeper taps (touch_gate.h:68,75-79) */
static void test_w_window_deport(void) {
    fresh();
    T.vis_used[0] = true;
    T.fish[N_FISH_MAX].x = 100.0f; T.fish[N_FISH_MAX].y = 100.0f;
    tap_at(100.0f, 100.0f, true, true);
    CHECK(touch_ui_selected(&U) == N_FISH_MAX, "the visitor passport is up");
    CHECK(render_passport_hit(120.0f, 330.0f) == PASSPORT_HIT_DEPORT, "the DEPORT button point");
    /* the second press began 0.12 s after the card appeared: spent. Clock to the
     * press moment first, so the press stamp reads the press time, not a leftover. */
    touch_ui_clock(&U, 0.12);
    touch_ui_begin(&U, &T, 120.0f, 330.0f);
    int r1 = touch_ui_end(&U, &T, 120.0f, 330.0f);
    CHECK(r1 == TOUCH_UI_SPENT, "the opening tap's double: DEPORT spent");
    CHECK(!T.fish[N_FISH_MAX].deported, "the opening tap's double: DEPORT spent");
    /* past the 0.2 s window: DEPORT acts */
    touch_ui_clock(&U, 0.6);
    touch_ui_begin(&U, &T, 120.0f, 330.0f);
    touch_ui_end(&U, &T, 120.0f, 330.0f);
    CHECK(T.fish[N_FISH_MAX].deported, "past the window: DEPORT sends the visitor home");
}

static void test_w_window_name(void) {
    fresh();
    place_seahorse();
    tap_at(T.sh_x, T.sh_y, true, true);
    CHECK(touch_ui_selected(&U) == RENDER_CARD_SEAHORSE, "the seahorse card is up");
    int bx, by, bw, bh;
    CHECK(render_crit_name_box(RENDER_CARD_SEAHORSE, &bx, &by, &bw, &bh), "the NAME box exists");
    float nx = bx + bw / 2.0f, ny = by + bh / 2.0f;
    touch_ui_clock(&U, 0.12);
    touch_ui_begin(&U, &T, nx, ny);
    int r1 = touch_ui_end(&U, &T, nx, ny);
    CHECK(r1 == TOUCH_UI_SPENT, "the opening tap's double: NAME spent");
    CHECK(!touch_ui_milestones_wanted(&U), "the opening tap's double: NAME spent");
    touch_ui_clock(&U, 0.6);
    touch_ui_begin(&U, &T, nx, ny);
    touch_ui_end(&U, &T, nx, ny);
    CHECK(touch_ui_milestones_wanted(&U), "past the window: NAME sets milestones wanted");
}

/* THE TOUCH RULE W window on SHELVE: the opening tap's double within 0.2 s is spent. */
static void test_w_window_shelve(void) {
    fresh();
    place_snail();
    tap_at(T.snail_x, T.snail_y, true, true);
    CHECK(touch_ui_selected(&U) == RENDER_CARD_SNAIL, "the snail card is up");
    int bx, by, bw, bh;
    CHECK(render_crit_shelve_box(RENDER_CARD_SNAIL, &bx, &by, &bw, &bh), "the SHELVE box exists");
    float sx = bx + bw / 2.0f, sy = by + bh / 2.0f;
    touch_ui_clock(&U, 0.12);
    touch_ui_begin(&U, &T, sx, sy);
    int r1 = touch_ui_end(&U, &T, sx, sy);
    CHECK(r1 == TOUCH_UI_SPENT, "the opening tap's double: SHELVE spent");
    touch_ui_clock(&U, 0.6);
    touch_ui_begin(&U, &T, sx, sy);
    int r2 = touch_ui_end(&U, &T, sx, sy);
    CHECK(r2 == TOUCH_UI_SHELVE, "past the window: SHELVE arms");
}

/* I2: a link drop / reconnect / reset must drop the held finger and every core
 * state; a fresh tap afterwards still opens a card. */
static void test_remote_reset_clears_state(void) {
    fresh();
    touch_ui_begin(&U, &T, 120.0f, 150.0f);
    CHECK(touch_ui_finger_down(&U), "finger down after begin");
    touch_ui_reset(&U);
    CHECK(!touch_ui_finger_down(&U), "reset drops the held finger");
    CHECK(touch_ui_selected(&U) == -1, "reset drops the open card");
    CHECK(touch_ui_last_tool(&U) == TOOL_HAND, "reset restores the bare-hand tool");
    CHECK(!touch_ui_milestones_wanted(&U), "reset clears the milestones intent");
    one_fish_at(120.0f, 150.0f);
    tap_at(120.0f, 150.0f, true, true);
    CHECK(touch_ui_selected(&U) == 0, "a fresh tap opens a card after reset");
}

/* I4: the W window guards only DEPORT / SHELVE / NAME; an empty-glass tap that
 * closes the fish card within 0.2 s must still dismiss it. */
static void test_w_window_keeps_dismiss(void) {
    fresh();
    one_fish_at(120.0f, 150.0f);
    tap_at(120.0f, 150.0f, true, true);
    CHECK(touch_ui_selected(&U) == 0, "the fish card is up");
    touch_ui_clock(&U, 0.12);
    touch_ui_tap(&U, &T, 220.0f, 250.0f, true, true);
    CHECK(touch_ui_selected(&U) == -1, "empty glass still dismisses within the W window");
}

int selftest_touch_ui(void) {
    fails = 0;
    test_feed_surface();
    test_card_empty_glass_closes();
    test_card_slow_press_closes();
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
    test_finger_lifecycle();
    test_hold_calm_boundaries();
    test_decor_hold_boundaries();
    test_feed_drag_boundaries();
    test_card_owns_glass();
    test_card_switch_and_next();
    test_slide_lift_no_card();
    test_slide_lift_no_tool();
    test_slide_lift_still_feeds();
    test_knock_bypasses();
    test_octopus_body_card();
    test_chip_done_no_card();
    test_breed_tool_flow();
    test_w_window_deport();
    test_w_window_name();
    test_w_window_shelve();
    test_remote_reset_clears_state();
    test_w_window_keeps_dismiss();
    if (fails) { printf("touch-ui: %d check(s) FAILED\n", fails); return 1; }
    printf("touch-ui: feed, card dismiss, 38 px + snapshot, visitor, crab coin, snail/urchin/"
           "seahorse/shrimp cards, crab scare, tool lock, GIVE modal, 10 s auto-dismiss, synthetic "
           "finger, hold/decor/feed-drag boundaries, card-owned glass + slow dismiss, card switch / NEXT, still "
           "gate, knock bypass, octopus body, W window: all passed\n");
    return 0;
}

/* plain-gcc standalone target (make touch-ui-test): no SDL, no sim main. */
#ifdef TOUCH_UI_STANDALONE_MAIN
int main(void) { return selftest_touch_ui(); }
#endif
