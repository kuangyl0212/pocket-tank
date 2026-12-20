/* touch_ui.c — the bare-glass touch semantic core. See touch_ui.h for the
 * scope and the action order; every non-obvious judgment cites the line in
 * firmware/main/touch_port_ft3168.c it mirrors. */
#include "touch_ui.h"

#include "render.h"
#include "progression.h"
#include "collection.h"
#include "tank_link.h"
#include "passport.h"
#include "tank_events.h"
#include "touch_gate.h"

#include <math.h>

/* the fish / visitor hit radius: 38 px against the press snapshot and the
 * current position, whichever is closer (touch_port_ft3168.c:1303-1307) */
#define TOUCH_UI_FISH_R 38.0f

/* held long enough for the calm hold, and still (touch_port_ft3168.c:996) */
#define HOLD_CALM_US    300000
#define HOLD_CALM_DY    30.0f
/* a still press on a piece opens its placement page (touch_port_ft3168.c:991) */
#define DECOR_HOLD_US   700000
#define DECOR_HOLD_PX   24.0f
/* drag down from the top edge feeds the tank (touch_port_ft3168.c:1354) */
#define FEED_DRAG_TOP   60.0f
#define FEED_DRAG_DY    40.0f

static bool sel_valid(const tank_t *t, int sel) {
    if (sel >= 0 && sel < t->n_fish) return true;
    if (tank_is_visitor(sel) && t->vis_used[sel - N_FISH_MAX]) return true;
    switch (sel) {
    case RENDER_CARD_SNAIL: case RENDER_CARD_SHRIMP: case RENDER_CARD_URCHIN:
    case RENDER_CARD_SEAHORSE: case RENDER_CARD_CRAB: case RENDER_CARD_OCTOPUS:
        return true;
    }
    return false;
}

/* stamp the card's 10 s timer; the W-window baseline (card_us) moves only when
 * the card identity changes - a tap on the same card never re-arms it
 * (touch_gate.h:63-65; touch_port_ft3168.c:1368) */
static void stamp_sel(touch_ui_t *u, int sel) {
    if (sel != u->sel) u->card_us = u->now_us;
    u->sel = sel;
    u->sel_us = u->now_us;
}

/* lazy 10 s expiry / stale-card drop, the same check touch_ui_tick runs: a tap
 * that slips past a missed frame must not leave a stale card up (review I5) */
static void lazy_expire(touch_ui_t *u, const tank_t *t) {
    if (u->sel >= 0 && !sel_valid(t, u->sel)) u->sel = -1;
    if (u->sel >= 0 && u->now_us - u->sel_us > TOUCH_UI_CARD_AUTO_US) u->sel = -1;
}

/* THE TOUCH RULE W window: a press that began within TAP_W_US of the card
 * appearing is its opening tap's double, spent (touch_gate.h:75-79). Only a
 * live synthetic finger carries a press stamp; a direct one-shot tap has none. */
static bool opening_spent(touch_ui_t *u) {
    if (u->sel < 0) return false;                 /* no card up: there is no opening to double */
    if (!u->finger.down) return false;
    return hold_spent_us_at(&u->card_us, u->finger.press_us, u->now_us, TAP_W_US);
}

static int toggle_card(int cur, int card) { return cur == card ? -1 : card; }

void touch_ui_init(touch_ui_t *u) {
    u->sel = -1;
    u->sel_us = 0;
    u->card_us = 0;
    u->last_tool = TOOL_HAND;
    u->milestones_wanted = false;
    u->snap_on = false;
    u->now_us = 0;
    u->finger.down = false;
    u->finger.press_x = u->finger.press_y = 0;
    u->finger.x = u->finger.y = 0;
    u->finger.press_us = 0;
}

void touch_ui_reset(touch_ui_t *u) { touch_ui_init(u); }

void touch_ui_clock(touch_ui_t *u, double now_s) {
    u->now_us = (int64_t)(now_s * 1000000.0);
}

void touch_ui_press_snapshot(touch_ui_t *u, const tank_t *t) {
    for (int i = 0; i < N_FISH_SLOTS; i++) {
        u->snap_x[i] = t->fish[i].x;
        u->snap_y[i] = t->fish[i].y;
    }
    u->snap_on = true;
}

int touch_ui_selected(const touch_ui_t *u) { return u->sel; }

bool touch_ui_milestones_wanted(const touch_ui_t *u) { return u->milestones_wanted; }

int touch_ui_last_tool(const touch_ui_t *u) { return u->last_tool; }

static int card_button_core(touch_ui_t *u, tank_t *t, float x, float y, bool still) {
    lazy_expire(u, t);
    const int sel = u->sel;

    /* a sliding lift answers no button: the whole card chain sits behind the
     * `still` gate on the board (touch_port_ft3168.c:1074) */
    if (!still) return TOUCH_UI_NONE;

    /* a tool in hand owns the glass: only its chip's DONE answers a tap
     * (touch_port_ft3168.c:1174-1185). The breeding tool's own pair flow
     * answers the glass (ft3168:1178-1183, 1202); its chip DONE is that
     * flow's first branch. An ignored press drops any card that was up
     * (ft3168:1176). */
    if (t->tool != TOOL_HAND) {
        if (t->tool == TOOL_BREED) {
            u->sel = -1;
            int b = render_breed_tap(t, x, y);
            u->last_tool = t->tool;
            return b == RENDER_BT_NONE ? TOUCH_UI_NONE : TOUCH_UI_BREED;
        }
        if (render_tool_chip_hit(t, x, y)) {
            tank_set_tool(t, TOOL_HAND);
            u->last_tool = TOOL_HAND;
            u->sel = -1;
            return TOUCH_UI_TOOL;
        }
        u->sel = -1;
        return TOUCH_UI_NONE;
    }

    /* GIVE tile in the fish card's toolbox (ft3168:1191-1194) */
    if (sel >= 0 && sel < t->n_fish && render_give_hit(t, sel, x, y)) {
        render_give_tap(t, sel);
        stamp_sel(u, sel);
        return TOUCH_UI_GIVE_MODAL;
    }

    /* the fish card's toolbar: pick a tool up, or put the one in hand back
     * (ft3168:1196-1202) */
    if (sel >= 0 && sel < t->n_fish) {
        int tl = render_tools_hit(t, sel, x, y);
        if (tl >= 0) {
            tank_set_tool(t, t->tool == tl ? TOOL_HAND : tl);
            if (t->tool == TOOL_BREED) render_breed_tool_up(t);
            u->last_tool = t->tool;
            stamp_sel(u, -1);
            return TOUCH_UI_TOOL;
        }
    }

    /* the tool chip's DONE, with no fish card up (ft3168:1204-1207) */
    if ((sel < 0 || sel >= t->n_fish) && render_tool_chip_hit(t, x, y)) {
        tank_set_tool(t, TOOL_HAND);
        u->last_tool = TOOL_HAND;
        return TOUCH_UI_TOOL;
    }

    /* the visitor's passport buttons (ft3168:1209-1228) */
    if (tank_is_visitor(sel) && t->vis_used[sel - N_FISH_MAX]) {
        int ph = render_passport_hit(x, y);
        if (ph == PASSPORT_HIT_DEPORT) {
            if (opening_spent(u)) { stamp_sel(u, sel); return TOUCH_UI_SPENT; }  /* W window: the opening tap's double */
            tank_link_deport(t, sel);
            u->sel = -1;
            return TOUCH_UI_CARD_CLOSE;
        }
        if (ph == PASSPORT_HIT_COLLECT) {
            collection_add(t, sel - N_FISH_MAX);
            stamp_sel(u, sel);
            return TOUCH_UI_COLLECT;
        }
        if (ph == PASSPORT_HIT_CARD) {
            stamp_sel(u, sel);
            return TOUCH_UI_CARD_OPEN;
        }
        return TOUCH_UI_NONE;
    }

    /* the NEXT FISH arrow beside the fish card (ft3168:1229-1234) */
    if (sel >= 0 && sel < t->n_fish && render_next_hit(x, y)) {
        int was = sel;
        u->sel = render_next_fish(t, sel);
        stamp_sel(u, u->sel);
        if (u->sel != was) tank_emit(TEV_WHEEL_TICK, -1);
        return TOUCH_UI_NEXT;
    }

    /* a critter card's arrows (ft3168:1236-1242) */
    if (render_critter_here(t, sel) && render_critter_nav_hit(sel, x, y)) {
        int dir = render_critter_nav_hit(sel, x, y), was = sel;
        u->sel = render_critter_step(t, sel, dir);
        stamp_sel(u, u->sel);
        if (u->sel != was) tank_emit(TEV_WHEEL_TICK, -1);
        return TOUCH_UI_NAV;
    }

    /* the critter card's SHELVE: asked twice, then onto the shelf
     * (ft3168:1244-1254) */
    if (render_critter_shelve_hit(t, sel, x, y)) {
        if (opening_spent(u)) { stamp_sel(u, sel); return TOUCH_UI_SPENT; }    /* W window */
        int r = render_critter_shelve_tap(t, sel, x, y);
        int item = render_crit_item_of_card(sel);
        if (r == CRIT_SHELVE_GO && progression_shelve(t, item)) {
            tank_emit(TEV_CONFIRM, -1);
            u->sel = -1;
            return TOUCH_UI_SHELVE;
        }
        stamp_sel(u, sel);
        return TOUCH_UI_SHELVE;
    }

    /* the critter card's NAME: the rename wheel is a setup flow outside this
     * core; the card only asks the App to open milestones (ft3168:1256-1266) */
    if (render_critter_name_hit(t, sel, x, y)) {
        if (opening_spent(u)) { stamp_sel(u, sel); return TOUCH_UI_SPENT; }    /* W window */
        u->milestones_wanted = true;
        return TOUCH_UI_NAME;
    }

    /* a tap ON the fish card's body: the milestones page (ft3168:1268-1281).
     * Critter cards and visitor passports are excluded; the ready-to-evolve
     * reveal is a setup flow, not mirrored here. */
    if (sel >= 0 && sel != RENDER_CARD_SNAIL && sel != RENDER_CARD_SHRIMP &&
        sel != RENDER_CARD_URCHIN && sel != RENDER_CARD_SEAHORSE &&
        sel != RENDER_CARD_CRAB && sel != RENDER_CARD_OCTOPUS &&
        !tank_is_visitor(sel) && RENDER_CARD_HIT(x, y)) {
        u->milestones_wanted = true;
        return TOUCH_UI_MILESTONES_WANTED;
    }

    /* the crab card's COLLECT (ft3168:1282-1286) */
    if (sel == RENDER_CARD_CRAB && render_crab_collect_hit(t, x, y)) {
        tank_crab_tap(t, t->cr_x);
        stamp_sel(u, sel);
        return TOUCH_UI_COLLECT;
    }

    /* the octopus card's COLLECT (ft3168:1287-1290) */
    if (sel == RENDER_CARD_OCTOPUS && render_octo_collect_hit(t, x, y)) {
        tank_octopus_collect(t);
        stamp_sel(u, sel);
        return TOUCH_UI_COLLECT;
    }

    return TOUCH_UI_NONE;
}

int touch_ui_card_button(touch_ui_t *u, tank_t *t, float x, float y) {
    /* the explicit card verb (`ui card`) is a deliberate press: still by definition */
    return card_button_core(u, t, x, y, true);
}

int touch_ui_tap(touch_ui_t *u, tank_t *t, float x, float y, bool quick, bool still) {
    lazy_expire(u, t);
    int r = card_button_core(u, t, x, y, still);
    if (r != TOUCH_UI_NONE) return r;

    if (!still) return TOUCH_UI_NONE;                 /* a sliding lift answers no fish, critter or water tap (ft3168:1074) */
    /* a slow press was the hold (ft3168:1292) - except with a card up: it owns
     * the glass, so a still slow lift is the dismissal, not a hold */
    if (!quick && u->sel < 0) return TOUCH_UI_NONE;
    if (t->tool != TOOL_HAND) { u->sel = -1; return TOUCH_UI_NONE; }   /* the tool in hand: DONE first (ft3168:1174) */

    /* the octopus's raised sand dollar first in line, then the crab's
     * (ft3168:1293-1301) */
    if (tank_octopus_find_hit(t, x, y)) { tank_octopus_tap(t, x, y); return TOUCH_UI_COIN; }
    if (tank_crab_find_hit(t, x, y))    { tank_crab_tap(t, x);     return TOUCH_UI_COIN; }

    /* fish first; only an empty tap reaches the water (ft3168:1307-1319) */
    int best = -1;
    float bd = TOUCH_UI_FISH_R * TOUCH_UI_FISH_R;
    for (int i = 0; i < t->n_fish; i++) {
        float bx = t->fish[i].x - x, by = t->fish[i].y - y;
        float d2 = bx * bx + by * by;
        if (u->snap_on) {
            float ax = u->snap_x[i] - x, ay = u->snap_y[i] - y;
            float a2 = ax * ax + ay * ay;
            if (a2 < d2) d2 = a2;
        }
        if (d2 < bd) { bd = d2; best = i; }
    }
    for (int k = 0; k < N_VISIT_MAX; k++) {           /* visitors: their passport */
        if (!t->vis_used[k]) continue;
        int v = N_FISH_MAX + k;
        float bx = t->fish[v].x - x, by = t->fish[v].y - y;
        float d2 = bx * bx + by * by;
        if (d2 < bd) { bd = d2; best = v; }
    }
    if (best >= 0) {
        u->sel = (best == u->sel) ? -1 : best;
        stamp_sel(u, u->sel);
        return u->sel >= 0 ? TOUCH_UI_CARD_OPEN : TOUCH_UI_CARD_CLOSE;
    }

    /* the other critters, in the board's order (ft3168:1322-1345) */
    if (tank_snail_hit(t, x, y)) {
        u->sel = toggle_card(u->sel, RENDER_CARD_SNAIL);
        stamp_sel(u, u->sel);
    } else if (tank_urchin_hit(t, x, y)) {
        u->sel = toggle_card(u->sel, RENDER_CARD_URCHIN);
        stamp_sel(u, u->sel);
    } else if (tank_crab_hit(t, x, y)) {
        int taps = tank_crab_tap(t, x);
        if (taps == 1) u->sel = toggle_card(u->sel, RENDER_CARD_CRAB);
        else if (taps >= 3 && u->sel == RENDER_CARD_CRAB) u->sel = -1;
        stamp_sel(u, u->sel);
    } else if (tank_octopus_hit(t, x, y)) {
        u->sel = toggle_card(u->sel, RENDER_CARD_OCTOPUS);
        stamp_sel(u, u->sel);
    } else if (tank_seahorse_hit(t, x, y)) {
        u->sel = toggle_card(u->sel, RENDER_CARD_SEAHORSE);
        stamp_sel(u, u->sel);
    } else if (tank_shrimp_hit(t, x, y)) {
        int taps = tank_shrimp_tap(t, x, y);
        if (taps == 1) u->sel = toggle_card(u->sel, RENDER_CARD_SHRIMP);
        else if (taps >= 3) u->sel = -1;
        stamp_sel(u, u->sel);
    } else if (u->sel >= 0) {
        u->sel = -1;                                  /* card up: empty glass just dismisses it
                                                         (ft3168:1346-1348): no feed, no burst */
        return TOUCH_UI_CARD_CLOSE;
    } else {
        tank_touch_tap_once(t, x, y);   /* remote: one click, no local burst count */
        return TOUCH_UI_TAP;
    }
    return u->sel >= 0 ? TOUCH_UI_CARD_OPEN : TOUCH_UI_CARD_CLOSE;
}

int touch_ui_tick(touch_ui_t *u, tank_t *t, double now_s) {
    u->now_us = (int64_t)(now_s * 1000000.0);
    if (u->sel >= 0 && !sel_valid(t, u->sel)) u->sel = -1;
    if (u->sel >= 0 && u->now_us - u->sel_us > TOUCH_UI_CARD_AUTO_US) u->sel = -1;
    return u->sel;
}

/* ---- synthetic finger (the phone's press / drag / release verbs) ---- */

void touch_ui_begin(touch_ui_t *u, tank_t *t, float x, float y) {
    u->finger.down = true;
    u->finger.press_x = u->finger.x = x;
    u->finger.press_y = u->finger.y = y;
    u->finger.press_us = u->now_us;
    touch_ui_press_snapshot(u, t);
    if (t->tool == TOOL_BREED) render_tap_press(t->clock);   /* the breed card's opening-tap W window reads this press stamp */
    tank_touch_press(t);
}

void touch_ui_move(touch_ui_t *u, tank_t *t, float x, float y) {
    if (!u->finger.down) return;
    u->finger.x = x;
    u->finger.y = y;
    if (u->sel >= 0) return;                 /* a card owns the glass: no stroke to the water */
    tank_touch_drag(t, x, y);
    int64_t held = u->now_us - u->finger.press_us;
    if (t->tool == TOOL_HAND && held > HOLD_CALM_US &&
        fabsf(y - u->finger.press_y) < HOLD_CALM_DY)
        tank_touch_hold(t, x, y);
}

int touch_ui_end(touch_ui_t *u, tank_t *t, float x, float y) {
    touch_finger_t *f = &u->finger;
    if (!f->down) return TOUCH_UI_NONE;
    f->x = x;
    f->y = y;

    const int64_t held_us = u->now_us - f->press_us;
    const float dx = x - f->press_x, dy = y - f->press_y;
    const bool still = tap_still(dx, dy);
    const bool quick = tap_quick(held_us);

    /* 1. card buttons answer a firm press, but only a still lift (A FIRM PRESS,
     *    touch_gate.h; the ft3168 release chain's card branch sits behind `still`).
     *    The W-window guard reads the live finger stamp, so it must run while the
     *    finger still counts as down. */
    int r = still ? touch_ui_card_button(u, t, x, y) : TOUCH_UI_NONE;
    if (r != TOUCH_UI_NONE) { f->down = false; return r; }

    /* 2. a tool in hand owns the glass: only the chip's DONE answers (above);
     *    an ignored press drops any card that was up (ft3168:1176) */
    if (t->tool != TOOL_HAND) { u->sel = -1; f->down = false; return TOUCH_UI_NONE; }

    /* 3. a pull-down starting at the top edge feeds the tank (ft3168:1354).
     *    A card up owns the glass: this lift is swallowed, no pellets, card stays */
    if (u->sel < 0 &&
        f->press_y - tank_glass_top(f->press_x) < FEED_DRAG_TOP && dy >= FEED_DRAG_DY) {
        tank_feed(t, x, 3);
        f->down = false;
        return TOUCH_UI_FEED;
    }

    /* 4. a slow press on the water is the hold, not a tap. A card up is the
     *    exception: the glass is the card's, so a still slow lift is the same
     *    dismissal. The phone sends a 400 ms press as `ui release`, never as
     *    `ui tap`, so gating the dismissal on the 350 ms tap window would leave
     *    the card with only the 10 s timer as a way out */
    if (!quick && u->sel < 0) {
        if (held_us > DECOR_HOLD_US &&
            fabsf(dx) < DECOR_HOLD_PX && fabsf(dy) < DECOR_HOLD_PX &&
            tank_decor_hit(t, f->press_x, f->press_y) >= 0) {
            f->down = false;
            return TOUCH_UI_DECOR_HOLD;
        }
        if (held_us > HOLD_CALM_US && fabsf(dy) < HOLD_CALM_DY) {
            tank_touch_hold(t, x, y);
            f->down = false;
            return TOUCH_UI_HOLD;
        }
        f->down = false;
        return TOUCH_UI_NONE;
    }

    /* 5. quick, or a slow still lift while a card is up: the full tap chain
     *    (coins, fish, visitors, critters, water). touch_ui_tap's own `still`
     *    guard still drops a lift that drifted, so a slow drag never dismisses
     *    and never feeds */
    r = touch_ui_tap(u, t, x, y, true, still);
    f->down = false;
    return r;
}

int touch_ui_knock(touch_ui_t *u, tank_t *t, float x, float y) {
    (void)u;
    tank_touch_tap_once(t, x, y);   /* remote: one knock, no local burst count */
    return TOUCH_UI_TAP;
}

bool touch_ui_finger_down(const touch_ui_t *u) { return u->finger.down; }

void touch_ui_finger_pos(const touch_ui_t *u, float *x, float *y) {
    if (x) *x = u->finger.x;
    if (y) *y = u->finger.y;
}
