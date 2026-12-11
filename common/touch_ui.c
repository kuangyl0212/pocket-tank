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

/* the fish / visitor hit radius: 38 px against the press snapshot and the
 * current position, whichever is closer (touch_port_ft3168.c:1303-1307) */
#define TOUCH_UI_FISH_R 38.0f

static void stamp_sel(touch_ui_t *u) {
    u->sel_us = u->now_us;
    u->card_us = u->now_us;
}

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

static int toggle_card(int cur, int card) { return cur == card ? -1 : card; }

void touch_ui_init(touch_ui_t *u) {
    u->sel = -1;
    u->sel_us = 0;
    u->card_us = 0;
    u->last_tool = TOOL_HAND;
    u->milestones_wanted = false;
    u->snap_on = false;
    u->now_us = 0;
}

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

int touch_ui_card_button(touch_ui_t *u, tank_t *t, float x, float y) {
    const int sel = u->sel;

    /* a tool in hand owns the glass: only its chip's DONE answers a tap
     * (touch_port_ft3168.c:1174-1185). The breed tool's own card flow is its
     * port's business; here it, too, answers only the chip. */
    if (t->tool != TOOL_HAND) {
        if (render_tool_chip_hit(t, x, y)) {
            tank_set_tool(t, TOOL_HAND);
            u->last_tool = TOOL_HAND;
            return TOUCH_UI_TOOL;
        }
        return TOUCH_UI_NONE;
    }

    /* GIVE tile in the fish card's toolbox (ft3168:1191-1194) */
    if (sel >= 0 && sel < t->n_fish && render_give_hit(t, sel, x, y)) {
        render_give_tap(t, sel);
        stamp_sel(u);
        return TOUCH_UI_GIVE_MODAL;
    }

    /* the fish card's toolbar: pick a tool up, or put the one in hand back
     * (ft3168:1196-1202) */
    if (sel >= 0 && sel < t->n_fish) {
        int tl = render_tools_hit(t, sel, x, y);
        if (tl >= 0) {
            tank_set_tool(t, t->tool == tl ? TOOL_HAND : tl);
            u->last_tool = t->tool;
            u->sel = -1;
            return TOUCH_UI_TOOL;
        }
    }

    /* the tool chip's DONE, with no fish card up (ft3168:1204-1207) */
    if (render_tool_chip_hit(t, x, y)) {
        tank_set_tool(t, TOOL_HAND);
        u->last_tool = TOOL_HAND;
        return TOUCH_UI_TOOL;
    }

    /* the visitor's passport buttons (ft3168:1209-1228) */
    if (tank_is_visitor(sel) && t->vis_used[sel - N_FISH_MAX]) {
        int ph = render_passport_hit(x, y);
        if (ph == PASSPORT_HIT_DEPORT) {
            tank_link_deport(t, sel);
            u->sel = -1;
            return TOUCH_UI_CARD_CLOSE;
        }
        if (ph == PASSPORT_HIT_COLLECT) {
            collection_add(t, sel - N_FISH_MAX);
            stamp_sel(u);
            return TOUCH_UI_COLLECT;
        }
        if (ph == PASSPORT_HIT_CARD) {
            stamp_sel(u);
            return TOUCH_UI_CARD_OPEN;
        }
        return TOUCH_UI_NONE;
    }

    /* the NEXT FISH arrow beside the fish card (ft3168:1229-1234) */
    if (sel >= 0 && sel < t->n_fish && render_next_hit(x, y)) {
        int was = sel;
        u->sel = render_next_fish(t, sel);
        stamp_sel(u);
        if (u->sel != was) tank_emit(TEV_WHEEL_TICK, -1);
        return TOUCH_UI_NEXT;
    }

    /* a critter card's arrows (ft3168:1236-1242) */
    if (render_critter_here(t, sel) && render_critter_nav_hit(sel, x, y)) {
        int dir = render_critter_nav_hit(sel, x, y), was = sel;
        u->sel = render_critter_step(t, sel, dir);
        stamp_sel(u);
        if (u->sel != was) tank_emit(TEV_WHEEL_TICK, -1);
        return TOUCH_UI_NAV;
    }

    /* the critter card's SHELVE: asked twice, then onto the shelf
     * (ft3168:1244-1254) */
    if (render_critter_shelve_hit(t, sel, x, y)) {
        int r = render_critter_shelve_tap(t, sel, x, y);
        int item = render_crit_item_of_card(sel);
        if (r == CRIT_SHELVE_GO && progression_shelve(t, item)) {
            tank_emit(TEV_CONFIRM, -1);
            u->sel = -1;
            return TOUCH_UI_SHELVE;
        }
        stamp_sel(u);
        return TOUCH_UI_SHELVE;
    }

    /* the critter card's NAME: the rename wheel is a setup flow outside this
     * core; the card only asks the App to open milestones (ft3168:1256-1266) */
    if (render_critter_name_hit(t, sel, x, y)) {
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
        stamp_sel(u);
        return TOUCH_UI_COLLECT;
    }

    /* the octopus card's COLLECT (ft3168:1287-1290) */
    if (sel == RENDER_CARD_OCTOPUS && render_octo_collect_hit(t, x, y)) {
        tank_octopus_collect(t);
        stamp_sel(u);
        return TOUCH_UI_COLLECT;
    }

    return TOUCH_UI_NONE;
}

int touch_ui_tap(touch_ui_t *u, tank_t *t, float x, float y, bool quick, bool still) {
    int r = touch_ui_card_button(u, t, x, y);
    if (r != TOUCH_UI_NONE) return r;

    if (!quick) return TOUCH_UI_NONE;                 /* a slow press was the hold (ft3168:1292) */
    if (t->tool != TOOL_HAND) return TOUCH_UI_NONE;    /* the tool in hand: DONE first (ft3168:1174) */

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
        stamp_sel(u);
        return u->sel >= 0 ? TOUCH_UI_CARD_OPEN : TOUCH_UI_CARD_CLOSE;
    }

    /* the other critters, in the board's order (ft3168:1322-1345) */
    if (tank_snail_hit(t, x, y)) {
        u->sel = toggle_card(u->sel, RENDER_CARD_SNAIL);
        stamp_sel(u);
    } else if (tank_urchin_hit(t, x, y)) {
        u->sel = toggle_card(u->sel, RENDER_CARD_URCHIN);
        stamp_sel(u);
    } else if (tank_crab_hit(t, x, y)) {
        int taps = tank_crab_tap(t, x);
        if (taps == 1) u->sel = toggle_card(u->sel, RENDER_CARD_CRAB);
        else if (taps >= 3 && u->sel == RENDER_CARD_CRAB) u->sel = -1;
        stamp_sel(u);
    } else if (tank_octopus_hit(t, x, y)) {
        u->sel = toggle_card(u->sel, RENDER_CARD_OCTOPUS);
        stamp_sel(u);
    } else if (tank_seahorse_hit(t, x, y)) {
        u->sel = toggle_card(u->sel, RENDER_CARD_SEAHORSE);
        stamp_sel(u);
    } else if (tank_shrimp_hit(t, x, y)) {
        int taps = tank_shrimp_tap(t, x, y);
        if (taps == 1) u->sel = toggle_card(u->sel, RENDER_CARD_SHRIMP);
        else if (taps >= 3) u->sel = -1;
        stamp_sel(u);
    } else if (u->sel >= 0) {
        u->sel = -1;                                  /* card up: empty glass just dismisses it
                                                         (ft3168:1346-1348): no feed, no burst */
        return TOUCH_UI_CARD_CLOSE;
    } else {
        tank_touch_tap(t, x, y);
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
