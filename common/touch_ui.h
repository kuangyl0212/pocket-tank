/* touch_ui.h — the bare-glass touch semantic core shared by the board's touch
 * ports (the FT3168 panel port and the companion/stub port).
 *
 * This core holds only the LIVE TANK's tap semantics: card buttons, fish /
 * visitor / critter hit-testing, the raised sand-dollar coins, and the water
 * fallback (feed / light burst / startle, judged by tank.c's burst state
 * machine). Whole-screen pages (settings, shop, keeper, collection, MY TANKS,
 * updates, battery, advanced, reset, the guide), the gift / swap cards, the
 * notice, the setup flow and the touch lock / quiet gate stay in the ports and
 * are deliberately NOT mirrored here.
 *
 * The action order mirrors firmware/main/touch_port_ft3168.c's release chain:
 * the card buttons first (GIVE tile, toolbar, tool chip, passport, NEXT,
 * critter arrows, SHELVE, NAME, the card body, crab / octopus COLLECT), then
 * the coins, the fish / visitors, the other critters, and only then the water.
 * A tap on empty glass with a card up dismisses the card and never reaches the
 * water (no feed, no light burst, no startle).
 */
#ifndef POCKET_TANK_TOUCH_UI_H
#define POCKET_TANK_TOUCH_UI_H

#include <stdbool.h>
#include <stdint.h>
#include "tank.h"

/* what a tap did (TOUCH_UI_NONE = nothing acted) */
enum {
    TOUCH_UI_NONE = 0,
    TOUCH_UI_SPENT,             /* the press was eaten by the opening-tap W window: no action acted */
    TOUCH_UI_CARD_OPEN,          /* a fish / visitor / critter card opened */
    TOUCH_UI_CARD_CLOSE,         /* a card was dismissed (tapped again, or empty glass) */
    TOUCH_UI_FEED,               /* a surface tap dropped pellets */
    TOUCH_UI_TAP,                /* a water tap reached tank_touch_tap (light / startle judged there) */
    TOUCH_UI_COIN,               /* a crab / octopus raised sand dollar was taken */
    TOUCH_UI_GIVE_MODAL,         /* the GIVE tile opened the GIVE modal */
    TOUCH_UI_TOOL,               /* a tool was picked up, or the chip DONE put it back */
    TOUCH_UI_NEXT,               /* the NEXT fish arrow stepped the card */
    TOUCH_UI_NAV,                /* a critter card's arrow stepped the card */
    TOUCH_UI_SHELVE,             /* SHELVE armed, or the critter went onto the shelf */
    TOUCH_UI_NAME,               /* NAME tapped: milestones_wanted set (no rename wheel here) */
    TOUCH_UI_COLLECT,            /* the crab / octopus card COLLECT took its sand dollar */
    TOUCH_UI_MILESTONES_WANTED,  /* the fish card body was tapped: milestones_wanted set */
    /* synthetic-finger release classifications (no board gesture maps to these) */
    TOUCH_UI_HOLD,               /* a still hold on the water: the fish come round it */
    TOUCH_UI_DECOR_HOLD,         /* a 700 ms still press on a piece: its placement page */
    TOUCH_UI_BREED,              /* the breeding tool answered a glass tap: a mate marked, the pair card, PAIR/UNPAIR/CANCEL or the chip DONE */
};

/* a card up this long auto-dismisses (touch_port_ft3168.c:1367) */
#define TOUCH_UI_CARD_AUTO_US 10000000

/* the one synthetic finger the phone's `press` / `drag` / `release` verbs drive
 * (the board has no glass; this mirrors what the FT3168 poll streams to the engine) */
typedef struct {
    bool down;
    float press_x, press_y;  /* where the finger went down (world px) */
    float x, y;              /* where it is now (world px) */
    int64_t press_us;        /* stamp the press began (u->now_us) */
} touch_finger_t;

typedef struct {
    int sel;                     /* current card: fish slot 0..n_fish-1, visitor N_FISH_MAX+k,
                                    RENDER_CARD_*; -1 none */
    int64_t sel_us;              /* stamp the current card appeared (the 10 s countdown) */
    int64_t card_us;             /* the card's first poll stamp (the double-tap window baseline) */
    int last_tool;               /* last tool picked up from the toolbar (TOOL_*), TOOL_HAND bare */
    bool milestones_wanted;       /* a card body / NAME tapped: the App should open milestones */
    /* press-time snapshot of the fish / visitor positions, recorded by the port
     * at the press so a fish that swam mid-tap still registers (ft3168:1307-1314) */
    float snap_x[N_FISH_SLOTS];
    float snap_y[N_FISH_SLOTS];
    bool snap_on;
    int64_t now_us;              /* core clock, microseconds (set by touch_ui_clock / touch_ui_tick) */
    /* the one synthetic finger the phone's `press` / `drag` / `release` verbs drive
     * (the board has no glass; this mirrors what the FT3168 poll streams to the engine) */
    touch_finger_t finger;
} touch_ui_t;

void touch_ui_init(touch_ui_t *u);
/* drop every core state: open card, finger, press stamps, snapshot and the
 * milestones intent. Called on link disconnect / power-on / a new session so a
 * finger held when the link dropped does not keep feeding the engine on reconnect. */
void touch_ui_reset(touch_ui_t *u);
/* set the core clock from seconds. CALL ORDER (per frame, before any press /
 * tap): touch_ui_clock first, then begin / move / tap / end. The clock must be
 * monotonic; a reset to the past spends no W-window press and degrades the 10 s
 * auto-dismiss to a no-op (same as the board). */
void touch_ui_clock(touch_ui_t *u, double now_s);
/* record the press-time position snapshot (call once, when the finger goes down) */
void touch_ui_press_snapshot(touch_ui_t *u, const tank_t *t);
/* one full tap (the port already classified press / release: `quick` = lifted under
 * TAP_QUICK_US, `still` = lifted within TAP_STILL_PX). Card buttons answer a firm
 * press at any length; the water / fish / critters want a quick tap. A sliding
 * lift (`still` = false) answers no button, fish, critter or water tap: only the
 * page swipe and the top-edge feed drag are outside this chain, and those are
 * port-level gestures. While a card is up the glass belongs to the card: the
 * top-edge feed drag is behind the card judgement too and is swallowed, no feed,
 * and a still lift on the empty glass dismisses the card at any length - the
 * phone sends a 400 ms press as `ui release`, never as `ui tap`, so the 350 ms
 * tap window must not be the only way in to the dismissal. */
int  touch_ui_tap(touch_ui_t *u, tank_t *t, float x, float y, bool quick, bool still);
/* card buttons only (no fish / visitor / critter / water fallback): the explicit
 * card verb calls this directly. A deliberate press is still by definition.
 * Returns an action code or NONE. */
int  touch_ui_card_button(touch_ui_t *u, tank_t *t, float x, float y);
/* per frame: drop a stale sel, run the 10 s auto-dismiss; returns the current card id.
 * MUST be called every frame: the lazy expiry in tap / card_button is a backstop,
 * not a substitute - a missed tick leaves the 10 s countdown unwound. */
int  touch_ui_tick(touch_ui_t *u, tank_t *t, double now_s);
int  touch_ui_selected(const touch_ui_t *u);
/* a card body / NAME tapped: the App should open milestones (cleared by the port) */
bool touch_ui_milestones_wanted(const touch_ui_t *u);
/* last tool picked up from the toolbar (TOOL_*), TOOL_HAND bare */
int  touch_ui_last_tool(const touch_ui_t *u);

/* ---- synthetic finger (the phone's press / drag / release verbs) ---- */

/* finger down at world point x,y: records the press-time snapshot and the stamp,
 * feeds tank_touch_press. A second begin while already down replaces the press. */
void touch_ui_begin(touch_ui_t *u, tank_t *t, float x, float y);
/* every frame while down: update the finger's place and stream the stroke to the
 * engine (tank_touch_drag; a settled hold once past the calm threshold). A card
 * up owns the glass: the stroke never reaches the water. */
void touch_ui_move(touch_ui_t *u, tank_t *t, float x, float y);
/* release: classify by held time and displacement, then route to the same release
 * chain the panel port runs. Returns the TOUCH_UI_* action code (NONE if nothing
 * acted). Idempotent: releasing with no finger down is NONE. */
int  touch_ui_end(touch_ui_t *u, tank_t *t, float x, float y);
/* a straight water knock: tank_touch_tap only (feed / light burst / startle are
 * judged there); cards, fish and critters are never hit-tested. */
int  touch_ui_knock(touch_ui_t *u, tank_t *t, float x, float y);
bool touch_ui_finger_down(const touch_ui_t *u);
void touch_ui_finger_pos(const touch_ui_t *u, float *x, float *y);

#endif
