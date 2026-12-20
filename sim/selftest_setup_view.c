/* selftest_setup_view.c 鈥?the setup view DTO: export, re-import, pixel parity. */
#include <stdio.h>
#include <string.h>
#include "tank.h"
#include "render.h"
#include "setup.h"
#include "ui_state.h"

static tank_t T;
static uint16_t fb_live[TANK_W * TANK_H];
static uint16_t fb_mirror[TANK_W * TANK_H];
static uint16_t fb_slot0[TANK_W * TANK_H];   /* the rename page with the pick on slot 0 (the bug's picture) */
static int fails;

#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n", (msg)); fails++; } } while (0)

static void two_fry(double clock_s) {
    tank_init(&T, 20261217u);
    while (T.n_fish < 2) if (tank_add_fish(&T, 0, 1) < 0) break;
    T.clock = clock_s;
}

/* ---- THE DOOR PAGES (2026-12-19): rename, about, place, birth rebuilt on the phone's side --------
   The wizard's eleven pages are re-injected by page number alone; the doors need more than a page
   (which fish, which decor item), so they come through setup_view_put_flow. The bar: the page the
   board draws itself and the page rebuilt from the view must be the same pixels. */
static void shot_live(void) { render_tank(&T, fb_live, TANK_W); render_setup(&T, fb_live, TANK_W, T.clock); }
static void shot_mirror(void) { render_tank(&T, fb_mirror, TANK_W); render_setup(&T, fb_mirror, TANK_W, T.clock); }

static void door_pages(void) {
    setup_view_t v;

    /* RENAME (16): the fish index is the one thing the view does not carry */
    two_fry(100.0);
    setup_cancel(&T);
    setup_begin_rename(&T, 1);
    CHECK(setup_is_rename() && setup_page() == SETUP_PG_RENAME, "rename opens on RENAME");
    shot_live();
    setup_view_get(&v);
    CHECK(v.page == SETUP_PG_RENAME, "rename exports its page");
    setup_cancel(&T);
    CHECK(!setup_active(), "cancel closes rename");
    setup_view_put(&T, &v);
    CHECK(!setup_active(), "put() alone still refuses the door pages");
    memset(&v, 0, sizeof v); v.page = SETUP_PG_RENAME;
    setup_view_put_flow(&T, &v, 1, 0);
    CHECK(setup_active() && setup_is_rename() && setup_page() == SETUP_PG_RENAME, "rename rebuilt from the view");
    shot_mirror();
    CHECK(memcmp(fb_live, fb_mirror, sizeof fb_live) == 0, "rename pixel parity");

    /* THE PICKED SLOT ON THE RENAME PAGE (2026-12-20): a tap on the third letter moves the board's
       pick to slot 2; the view exports that slot; a page rebuilt from the view lights the same slot
       rather than the first one. A slot out of range clamps the same way the wizard's does. */
    two_fry(100.0);
    setup_cancel(&T);
    setup_begin_rename(&T, 1);
    shot_live();
    memcpy(fb_slot0, fb_live, sizeof fb_live);          /* slot 0: the pick on the first letter */
    setup_activate(&T, SETUP_HIT_SLOT0 + 2);            /* tap the third letter */
    CHECK(setup_slot() == 2, "rename: a tap on the third letter moves the pick to slot 2");
    shot_live();
    CHECK(memcmp(fb_slot0, fb_live, sizeof fb_live) != 0, "rename: slot 2 is drawn differently from slot 0 (the light moved)");
    setup_view_get(&v);
    CHECK(v.page == SETUP_PG_RENAME && v.slot == 2, "rename exports the slot the pick is on");
    setup_cancel(&T);
    setup_view_put_flow(&T, &v, 1, 0);
    CHECK(setup_slot() == 2, "rename rebuilt from the view keeps slot 2 (the door flow used to reset it to 0)");
    shot_mirror();
    CHECK(memcmp(fb_live, fb_mirror, sizeof fb_live) == 0, "rename with slot 2: pixel parity");
    v.slot = 0;
    setup_view_put_flow(&T, &v, 1, 0);
    CHECK(setup_slot() == 0, "slot 0 still rebuilt as 0");
    v.slot = 99;
    setup_view_put_flow(&T, &v, 1, 0);
    CHECK(setup_slot() == FISH_NAME_MAX - 1, "a slot past the last letter clamps to the last");
    v.slot = -3;
    setup_view_put_flow(&T, &v, 1, 0);
    CHECK(setup_slot() == 0, "a slot below 0 clamps to 0");
    setup_cancel(&T);

    /* ABOUT (17) */
    two_fry(100.0);
    setup_cancel(&T);
    setup_begin_about(&T, 0);
    shot_live();
    setup_view_get(&v);
    CHECK(v.page == SETUP_PG_ABOUT, "about exports its page");
    setup_cancel(&T);
    memset(&v, 0, sizeof v); v.page = SETUP_PG_ABOUT;
    setup_view_put_flow(&T, &v, 0, 0);
    CHECK(setup_active() && setup_is_about() && setup_page() == SETUP_PG_ABOUT, "about rebuilt from the view");
    shot_mirror();
    CHECK(memcmp(fb_live, fb_mirror, sizeof fb_live) == 0, "about pixel parity");

    /* PLACE (15): the item is its own argument - the title is SD_ITEMS[item].name */
    two_fry(100.0);
    setup_cancel(&T);
    int item = -1;
    for (int i = 0; i < 64 && item < 0; i++) if (tank_decor_placeable(i)) item = i;
    CHECK(item >= 0, "the tank has a placeable decor");
    setup_begin_place(&T, item);
    CHECK(setup_is_place() && setup_page() == SETUP_PG_PLACE, "place opens on PLACE");
    shot_live();
    setup_view_get(&v);
    CHECK(v.page == SETUP_PG_PLACE, "place exports its page");
    setup_cancel(&T);
    memset(&v, 0, sizeof v); v.page = SETUP_PG_PLACE;
    setup_view_put_flow(&T, &v, -1, item);
    CHECK(setup_active() && setup_is_place() && setup_page() == SETUP_PG_PLACE, "place rebuilt from the view");
    shot_mirror();
    CHECK(memcmp(fb_live, fb_mirror, sizeof fb_live) == 0, "place pixel parity");

    /* BIRTH (11) */
    two_fry(100.0);
    setup_cancel(&T);
    setup_begin_birth(&T, 1);
    CHECK(setup_is_birth() && setup_page() == SETUP_PG_BORN, "birth opens on BORN");
    shot_live();
    setup_view_get(&v);
    CHECK(v.page == SETUP_PG_BORN, "birth exports its page");
    setup_cancel(&T);
    memset(&v, 0, sizeof v); v.page = SETUP_PG_BORN;
    setup_view_put_flow(&T, &v, 1, 0);
    CHECK(setup_active() && setup_is_birth() && setup_page() == SETUP_PG_BORN, "birth rebuilt from the view");
    shot_mirror();
    CHECK(memcmp(fb_live, fb_mirror, sizeof fb_live) == 0, "birth pixel parity");

    /* a fish index the tank does not have closes the page: page_fish() must never be -1 while a
       fish page is up (render_setup reads t->fish[s_fish]) */
    memset(&v, 0, sizeof v); v.page = SETUP_PG_RENAME;
    setup_view_put_flow(&T, &v, 7, 0);
    CHECK(!setup_active(), "a fish the tank does not have closes the page");
    setup_view_get(&v);
    CHECK(v.page == -1, "and nothing is exported");

    /* the wizard's own pages behave exactly as before through the same call */
    two_fry(100.0);
    setup_begin(&T);
    memset(&v, 0, sizeof v); v.page = SETUP_PG_COLORS_A;
    setup_view_put_flow(&T, &v, 3, 0);
    CHECK(setup_active() && setup_page() == SETUP_PG_COLORS_A, "wizard page still restored");
    setup_cancel(&T);

    /* the about page sits in the door range; the lab's own pages export their
       page number too now (Task FW), and walk in through setup_view_put_lab */
    two_fry(100.0);
    setup_begin_about(&T, 0);
    CHECK(setup_page() == SETUP_PG_ABOUT, "on ABOUT");
    CHECK(setup_page() >= SETUP_PG_BORN && setup_page() < SETUP_PG_N + 7, "ABOUT sits in the door range");
    setup_cancel(&T);
}

/* ---- THE REVEAL (Task C, 2026-12-19): page 16 with the evolve flag, and the
   phase the phone puts it at. The page number alone cannot say which flow this
   is - rename and the reveal share 16 - so the phone reads the flow token. */
static void reveal_page(void) {
    setup_view_t v;
    two_fry(100.0);
    setup_cancel(&T);
    memset(&v, 0, sizeof v); v.page = SETUP_PG_RENAME;
    setup_view_put_evo(&T, &v, 0, 0);
    CHECK(setup_active() && setup_is_evolve() && !setup_is_rename(), "the reveal stands on the rename page");
    CHECK(setup_page() == SETUP_PG_RENAME, "and page 16 is its number");
    CHECK(setup_fish() == 0, "about the fish it was opened for");
    CHECK(setup_evo_phase(&T) == SETUP_EVO_SHELLS, "phase 0: the three shells still shut");

    /* at_ms puts it at the board's own phase: 20 s into a reveal opened at 0 */
    setup_view_put_evo(&T, &v, 0, 0u);
    setup_view_put_evo(&T, &v, 0, 20000u);          /* opened at 20 s, now 100 s: long landed */
    CHECK(setup_evo_phase(&T) == SETUP_EVO_CHOOSE, "long after the tiles landed: CHOOSE ONE");

    render_tank(&T, fb_live, TANK_W);
    render_setup(&T, fb_live, TANK_W, T.clock);      /* draws; no crash on a fish that is in the tank */

    setup_view_put_evo(&T, &v, 99, 0);               /* a fish the tank does not have */
    CHECK(!setup_active(), "a fish the tank does not have closes the reveal");
    setup_view_get(&v);
    CHECK(v.page == -1, "and nothing is exported");

    /* the wizard's own pages still walk in through put_flow, not this door */
    setup_cancel(&T);
}

/* ---- THE LAB (Task B, 2026-12-19): pages 18..22 are about a fry that is not
   in the tank, so the view's 8 integers cannot carry them and the phone hands
   the fry over (setup_view_put_lab). The bar, again, is pixel parity with the
   page the board draws itself - and that the fish drawn is the one handed over,
   not a default one. */
static void lab_page(void) {
    setup_view_t v;
    char buf[2048];

    two_fry(100.0);
    T.sd_unlocks |= SD_ITEM_LAB;                     /* the lab is the keeper's, bought in the shop */
    setup_cancel(&T);
    setup_begin_lab(&T);
    CHECK(setup_is_lab() && setup_page() == SETUP_PG_LAB_BODY, "the lab opens on its BODY page");
    CHECK(setup_fish() == SETUP_LAB_SLOT, "about the slot past every fish the tank holds");
    const fish_t *live = setup_lab_fish();
    CHECK(live != NULL, "and the board has the fry");
    if (!live) return;
    fish_t fry = *live;                              /* what `ui setup`'s "lab" object carries */
    shot_live();

    /* the lab's own pages now export their page number and the wheel's slot, the
       same way the wizard and the door pages do (Task FW, 2026-12-19) */
    setup_view_get(&v);
    CHECK(v.page == SETUP_PG_LAB_BODY, "lab BODY exports its page");
    setup_activate(&T, SETUP_HIT_NEXT);              /* FINS */
    setup_activate(&T, SETUP_HIT_NEXT);              /* COLORS */
    setup_activate(&T, SETUP_HIT_NEXT);              /* NAME */
    CHECK(setup_page() == SETUP_PG_LAB_NAME, "lab reaches its NAME page");
    setup_activate(&T, SETUP_HIT_UP);                 /* write a first letter: slot 0 now has one */
    setup_activate(&T, SETUP_HIT_SLOT0 + 1);         /* move the pick to slot 1 */
    setup_view_get(&v);
    CHECK(v.page == SETUP_PG_LAB_NAME, "lab NAME exports its page");
    CHECK(v.slot == 1 && v.slot == setup_slot(), "and the picked slot follows the export");

    /* the board's reply names it, so the phone can draw the same page */
    CHECK(ui_state_json(buf, sizeof buf, UI_PAGE_SETUP) == UI_OK, "the setup reply is built");
    CHECK(strstr(buf, "\"lab\":{") != NULL, "and carries the lab's fry as an object");
    CHECK(strstr(buf, "\"shape\":") != NULL, "with the genes the pages are drawn from");
    CHECK(strstr(buf, "\"finl\":") != NULL, "the fins' three lengths too");

    setup_cancel(&T);
    CHECK(setup_lab_fish() == NULL, "the lab's fry goes with the pages");
    CHECK(ui_state_json(buf, sizeof buf, UI_PAGE_SETUP) == UI_OK, "the reply is built with the lab shut");
    CHECK(strstr(buf, "\"lab\":null") != NULL, "and then says so plainly");

    memset(&v, 0, sizeof v); v.page = SETUP_PG_LAB_BODY;
    setup_view_put_lab(&T, &v, &fry);
    CHECK(setup_active() && setup_is_lab() && setup_page() == SETUP_PG_LAB_BODY, "BODY rebuilt from the view");
    shot_mirror();
    CHECK(memcmp(fb_live, fb_mirror, sizeof fb_live) == 0, "BODY pixel parity");

    /* the fish drawn is the one handed over: a different body colour, a different page */
    fish_t other = fry;
    other.color ^= 0x00FF00u;
    setup_view_put_lab(&T, &v, &other);
    shot_mirror();
    CHECK(memcmp(fb_live, fb_mirror, sizeof fb_live) != 0, "another fry draws another page");

    /* the tube page, the one with the bench and POUR IT IN */
    setup_view_put_lab(&T, &v, &fry);
    setup_lab_goto(&T, SETUP_PG_LAB_TUBE);
    shot_live();
    memset(&v, 0, sizeof v); v.page = SETUP_PG_LAB_TUBE;
    setup_view_put_lab(&T, &v, &fry);
    CHECK(setup_page() == SETUP_PG_LAB_TUBE, "TUBE rebuilt from the view");
    shot_mirror();
    CHECK(memcmp(fb_live, fb_mirror, sizeof fb_live) == 0, "TUBE pixel parity");

    /* refusals: a page that is not the lab's, no fry, and a tank already holding the slot */
    memset(&v, 0, sizeof v); v.page = SETUP_PG_ABOUT;
    setup_view_put_lab(&T, &v, &fry);
    CHECK(!setup_active(), "a page outside 18..22 leaves the setup off");
    memset(&v, 0, sizeof v); v.page = SETUP_PG_LAB_FINS;
    setup_view_put_lab(&T, &v, NULL);
    CHECK(!setup_active(), "no fry, no page");
    int keep = T.n_fish;
    T.n_fish = SETUP_LAB_SLOT + 1;                   /* a fish already in the lab's slot */
    setup_view_put_lab(&T, &v, &fry);
    CHECK(!setup_active(), "and never over a fish the tank holds");
    T.n_fish = keep;
    setup_cancel(&T);
}

/* ---- THE ABOUT FLOW rebuilt on the phone (Task FW, 2026-12-19): 17 STORY,
   13 FAMILY, 14 NATURE. 13/14 are also birth-flow pages, so the flow flag has
   to travel with the page - setup_view_put_about, not put_flow (that one would
   dress FAMILY / NATURE as the birth flow). The bar, again, is pixel parity
   with the page the board draws itself. */
static void about_pages(void) {
    setup_view_t v;
    static uint16_t fb_about13[TANK_W * TANK_H];

    /* STORY (17) */
    two_fry(100.0);
    setup_cancel(&T);
    setup_begin_about(&T, 1);
    shot_live();
    setup_view_get(&v);
    CHECK(v.page == SETUP_PG_ABOUT, "about STORY exports its page");
    setup_cancel(&T);
    setup_view_put_about(&T, &v, 1);
    CHECK(setup_is_about() && setup_page() == SETUP_PG_ABOUT && setup_fish() == 1, "STORY rebuilt from the view");
    shot_mirror();
    CHECK(memcmp(fb_live, fb_mirror, sizeof fb_live) == 0, "STORY pixel parity");

    /* FAMILY (13): the board walks 17 -> 13 */
    two_fry(100.0);
    setup_cancel(&T);
    setup_begin_about(&T, 1);
    setup_activate(&T, SETUP_HIT_NEXT);
    CHECK(setup_page() == SETUP_PG_FAMILY, "about reaches FAMILY");
    shot_live();
    memcpy(fb_about13, fb_live, sizeof fb_about13);
    setup_cancel(&T);
    memset(&v, 0, sizeof v); v.page = SETUP_PG_FAMILY;
    setup_view_put_about(&T, &v, 1);
    CHECK(setup_is_about() && setup_page() == SETUP_PG_FAMILY && setup_fish() == 1, "FAMILY rebuilt from the view");
    shot_mirror();
    CHECK(memcmp(fb_live, fb_mirror, sizeof fb_live) == 0, "FAMILY pixel parity");

    /* NATURE (14): the board walks 17 -> 13 -> 14 */
    two_fry(100.0);
    setup_cancel(&T);
    setup_begin_about(&T, 1);
    setup_activate(&T, SETUP_HIT_NEXT);
    setup_activate(&T, SETUP_HIT_NEXT);
    CHECK(setup_page() == SETUP_PG_NATURE, "about reaches NATURE");
    shot_live();
    setup_cancel(&T);
    memset(&v, 0, sizeof v); v.page = SETUP_PG_NATURE;
    setup_view_put_about(&T, &v, 1);
    CHECK(setup_is_about() && setup_page() == SETUP_PG_NATURE && setup_fish() == 1, "NATURE rebuilt from the view");
    shot_mirror();
    CHECK(memcmp(fb_live, fb_mirror, sizeof fb_live) == 0, "NATURE pixel parity");

    /* the birth flow's FAMILY (13) dresses the same page differently: the two frames must differ */
    setup_cancel(&T);
    setup_begin_birth(&T, 1);
    setup_activate(&T, SETUP_HIT_NEXT);              /* NAME_NEW 12 */
    setup_activate(&T, SETUP_HIT_NEXT);              /* FAMILY 13 */
    CHECK(setup_page() == SETUP_PG_FAMILY, "birth reaches FAMILY");
    shot_mirror();
    CHECK(memcmp(fb_about13, fb_mirror, sizeof fb_about13) != 0, "about FAMILY differs from birth FAMILY");

    /* refusals: a fish the tank does not have, a page outside the three */
    setup_cancel(&T);
    memset(&v, 0, sizeof v); v.page = SETUP_PG_ABOUT;
    setup_view_put_about(&T, &v, 99);
    CHECK(!setup_active(), "a fish the tank does not have closes the about page");
    v.page = SETUP_PG_PLACE;
    setup_view_put_about(&T, &v, 1);
    CHECK(!setup_active(), "a page outside 17/13/14 leaves the setup off");
}

/* ---- CLEAR (Task FW, 2026-12-19): the place page hides every animal; once the
   view is put back to nothing, the next tank frame draws the fish again. */
static void clear_restores(void) {
    static uint16_t fb_ref[TANK_W * TANK_H];
    static uint16_t fb_noanimal[TANK_W * TANK_H];
    int item = -1;

    two_fry(100.0);
    setup_cancel(&T);
    render_tank(&T, fb_ref, TANK_W);                 /* reference: the plain live tank */
    render_tank(&T, fb_ref, TANK_W);                 /* a second frame: let static caches settle */

    for (int i = 0; i < 64 && item < 0; i++) if (tank_decor_placeable(i)) item = i;
    CHECK(item >= 0, "the tank has a placeable decor");
    setup_begin_place(&T, item);
    CHECK(setup_is_place(), "the place page is up");
    render_tank(&T, fb_noanimal, TANK_W);
    render_tank(&T, fb_noanimal, TANK_W);

    setup_view_put_flow(&T, NULL, -1, -1);
    CHECK(!setup_active() && !setup_is_place(), "put_flow(NULL,-1,-1) closes the page");
    render_tank(&T, fb_live, TANK_W);
    render_tank(&T, fb_live, TANK_W);
    CHECK(memcmp(fb_noanimal, fb_live, sizeof fb_noanimal) != 0, "the restored frame has the animals back");
    CHECK(memcmp(fb_ref, fb_live, sizeof fb_ref) == 0, "the restored frame matches the reference");
}

int main(void) {
    door_pages();
    reveal_page();
    lab_page();
    about_pages();
    clear_restores();
    two_fry(100.0);
    setup_begin(&T);
    CHECK(setup_active() && setup_page() == SETUP_PG_WELCOME, "wizard opens on WELCOME");

    for (int pg = 0; pg < SETUP_PG_N; pg++) {
        CHECK(setup_page() == pg, "page order");
        setup_view_t v;
        memset(&v, 0xAB, sizeof v);              /* get must clear padding too */
        setup_view_get(&v);
        char m[64];
        snprintf(m, sizeof m, "page %d exports", pg);
        CHECK(v.page == pg, m);

        render_tank(&T, fb_live, TANK_W);
        render_setup(&T, fb_live, TANK_W, T.clock);

        setup_cancel(&T);
        CHECK(!setup_active(), "cancel closes");
        setup_view_put(&T, &v);
        snprintf(m, sizeof m, "page %d restored", pg);
        CHECK(setup_active() && setup_page() == pg, m);

        render_tank(&T, fb_mirror, TANK_W);
        render_setup(&T, fb_mirror, TANK_W, T.clock);
        snprintf(m, sizeof m, "page %d pixel parity", pg);
        CHECK(memcmp(fb_live, fb_mirror, sizeof fb_live) == 0, m);

        if (pg + 1 < SETUP_PG_N) setup_activate(&T, SETUP_HIT_NEXT);
    }

    /* CARE + NEXT closes the wizard */
    setup_activate(&T, SETUP_HIT_NEXT);
    CHECK(!setup_active(), "CARE NEXT closes the wizard");
    setup_view_t v;
    setup_view_get(&v);
    CHECK(v.page == -1, "inactive exports -1");

    /* the door flows export their own page number now (Task A), and only walk in through
       setup_view_put_flow: the plain put stays the wizard's own 0..SETUP_PG_N-1 */
    setup_begin_rename(&T, 0);
    setup_view_get(&v);
    CHECK(v.page == SETUP_PG_RENAME, "rename exports its page");
    setup_cancel(&T);
    setup_view_put(&T, &v);
    CHECK(!setup_active(), "put() refuses a door page: setup stays off");

    /* SAME AS ITS BODY note is a tank-clock deadline, not a frame count */
    two_fry(100.0);
    setup_begin(&T);
    setup_activate(&T, SETUP_HIT_NEXT);   /* BODY_A */
    setup_activate(&T, SETUP_HIT_NEXT);   /* FINS_A */
    setup_activate(&T, SETUP_HIT_NEXT);   /* COLORS_A */
    CHECK(setup_page() == SETUP_PG_COLORS_A, "on COLORS_A");
    setup_view_t vn;
    memset(&vn, 0, sizeof vn);
    for (int i = 0; SETUP_HIT_ACC0 + i < SETUP_HIT_SHAPE0; i++) {
        setup_activate(&T, SETUP_HIT_ACC0 + i);   /* the accent equal to the body colour is struck out */
        setup_view_get(&vn);
        if (vn.note_until_ms) break;
    }
    CHECK(vn.note_until_ms == 102500u, "note deadline is clock + 2.5 s");
    setup_cancel(&T);
    setup_begin(&T);
    setup_view_put(&T, &vn);
    setup_view_t vb;
    setup_view_get(&vb);
    CHECK(vb.note_until_ms == 102500u, "deadline survives put");

    if (fails) { printf("selftest_setup_view FAIL (%d)\n", fails); return 1; }
    printf("selftest_setup_view PASS\n");
    return 0;
}
