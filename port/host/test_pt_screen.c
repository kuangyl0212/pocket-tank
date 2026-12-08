/* Host tests for the 240x240 ST7789 port's geometry.
 * TDD: written before pt_screen.c exists. Run with `make -C port/host test`.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include "pt_screen.h"

static int g_fail = 0;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            g_fail++;                                                     \
        }                                                                 \
    } while (0)

/* The fitted view. Landscape (448x368): full width, centred, 240/448 =
 * 0.535714... -> 197 rows, 21 above, 22 below. Square (TANK_240SQ, 448x448):
 * one scale both axes, the view fills the 240x240 panel, no bars. */
static void test_view_rect_fits_and_centres(void) {
    pt_rect_t r = pt_view_rect();
    CHECK(r.x == 0);
    CHECK(r.w == PT_PANEL_W);
#ifdef TANK_240SQ
    CHECK(r.h == 240);
    CHECK(r.y == 0);
#else
    CHECK(r.h == 197);
    CHECK(r.y == 21);
    CHECK((PT_PANEL_H - (r.y + r.h)) - r.y <= 1);   /* bottom bar vs top: at most 1 px apart */
#endif
    CHECK(r.y + r.h <= PT_PANEL_H);
}

/* Row 21 is the world's first row; 217 its last; 20 and 218 are letterbox. */
static void test_letterbox_rows(void) {
    int wx = -1, wy = -1;
#ifdef TANK_240SQ
    CHECK(pt_panel_to_world(10, 0, &wx, &wy));
    CHECK(wy == 0);
    CHECK(pt_panel_to_world(10, 239, &wx, &wy));
#else
    CHECK(!pt_panel_to_world(10, 20, &wx, &wy));
    CHECK(pt_panel_to_world(10, 21, &wx, &wy));
    CHECK(wy == 0);
    CHECK(pt_panel_to_world(10, 217, &wx, &wy));
    CHECK(wy >= PT_WORLD_H - 2);   /* the row shows the world\x27s last two */
    CHECK(!pt_panel_to_world(10, 218, &wx, &wy));
    CHECK(!pt_panel_to_world(10, 239, &wx, &wy));
#endif
}

/* The panel's columns must partition the world's: every world column used
 * once, in order, no gaps, no overlaps. */
static void test_x_spans_partition_world(void) {
    int next = 0;
    for (int px = 0; px < PT_PANEL_W; px++) {
        int x0, x1;
        pt_view_span_x(px, &x0, &x1);
        CHECK(x0 >= 0 && x1 < PT_WORLD_W);
        CHECK(x1 >= x0);
        CHECK(x0 == next);
        next = x1 + 1;
    }
    CHECK(next == PT_WORLD_W);
}

/* ... and so must the view's rows. */
static void test_y_spans_partition_world(void) {
    pt_rect_t r = pt_view_rect();
    int next = 0;
    for (int py = r.y; py < r.y + r.h; py++) {
        int y0, y1;
        pt_view_span_y(py, &y0, &y1);
        CHECK(y0 >= 0 && y1 < PT_WORLD_H);
        CHECK(y1 >= y0);
        CHECK(y0 == next);
        next = y1 + 1;
    }
    CHECK(next == PT_WORLD_H);
}

/* A solid colour survives the box filter unchanged. */
static void test_sample_solid_colour(void) {
    uint16_t fb[4] = { 0xF800, 0xF800, 0xF800, 0xF800 };   /* red */
    CHECK(pt_sample(fb, 2, 0, 0) == 0xF800);
}

/* Four corners averaged, per channel: R (31,0,0,31)=15.5->16, G (0,63,0,63)=31.5->32,
 * B (0,0,31,31)=15.5->16 => 0x8410. */
static void test_sample_box_average(void) {
    uint16_t fb[4] = { 0xF800, 0x07E0, 0x001F, 0xFFFF };
    CHECK(pt_sample(fb, 2, 0, 0) == 0x8410);
}

/* The panel wants RGB565 high byte first; the buffer is little-endian. */
static void test_wire_order(void) {
    CHECK(pt_wire(0xF800) == 0x00F8);
    CHECK(pt_wire(0x00F8) == 0xF800);
}

/* World -> panel -> world lands within one source span of where it started. */
static void test_roundtrip_within_two_pixels(void) {
    for (int wx = 0; wx < PT_WORLD_W; wx += 37) {
        for (int wy = 0; wy < PT_WORLD_H; wy += 29) {
            int px, py;
            pt_world_to_panel(wx, wy, &px, &py);
            CHECK(px >= 0 && px < PT_PANEL_W);
#ifdef TANK_240SQ
            CHECK(py >= 0 && py < 240);
#else
            CHECK(py >= 21 && py < 218);
#endif
            int bx, by;
            CHECK(pt_panel_to_world(px, py, &bx, &by));
            CHECK(bx - wx <= 2 && wx - bx <= 2);
            CHECK(by - wy <= 2 && wy - by <= 2);
        }
    }
}

/* Panel columns are strictly increasing in world x: no column maps backwards. */
static void test_panel_is_monotonic(void) {
    int last = -1;
    for (int px = 0; px < PT_PANEL_W; px++) {
        int x0, x1;
        pt_view_span_x(px, &x0, &x1);
        CHECK(x0 > last);
        last = x0;
    }
}

int main(void) {
    test_view_rect_fits_and_centres();
    test_letterbox_rows();
    test_x_spans_partition_world();
    test_y_spans_partition_world();
    test_sample_solid_colour();
    test_sample_box_average();
    test_wire_order();
    test_roundtrip_within_two_pixels();
    test_panel_is_monotonic();

    if (g_fail) {
        printf("%d check(s) FAILED\n", g_fail);
        return 1;
    }
    printf("all screen checks passed\n");
    return 0;
}

