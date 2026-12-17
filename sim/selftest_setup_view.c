/* selftest_setup_view.c — the setup view DTO: export, re-import, pixel parity. */
#include <stdio.h>
#include <string.h>
#include "tank.h"
#include "render.h"
#include "setup.h"

static tank_t T;
static uint16_t fb_live[TANK_W * TANK_H];
static uint16_t fb_mirror[TANK_W * TANK_H];
static int fails;

#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n", (msg)); fails++; } } while (0)

static void two_fry(double clock_s) {
    tank_init(&T, 20261217u);
    while (T.n_fish < 2) if (tank_add_fish(&T, 0, 1) < 0) break;
    T.clock = clock_s;
}

int main(void) {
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

    /* a non-wizard flow is not exported */
    setup_begin_rename(&T, 0);
    setup_view_get(&v);
    CHECK(v.page == -1, "rename exports -1");
    setup_cancel(&T);
    setup_view_put(&T, &v);
    CHECK(!setup_active(), "put(-1) keeps setup off");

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
