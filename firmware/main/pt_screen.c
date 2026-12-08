/* pt_screen.c — see pt_screen.h. Integer math only, no float: the spans
 * partition the world exactly, so the frame is a true box downsample. */
#include "pt_screen.h"

#ifdef TANK_240SQ
#define VIEW_H 240          /* 448 * 240 / 448 = 240: the square fills the panel, no bars */
#define VIEW_Y 0
#else
#define VIEW_H 197          /* 368 * 240 / 448 = 197.14 -> 197 */
#define VIEW_Y ((PT_PANEL_H - VIEW_H) / 2)   /* 21, 22 rows below */
#endif

/* round(n * total / out), integer */
static int rnd(int n, int total, int out) { return (n * total + out / 2) / out; }

pt_rect_t pt_view_rect(void) {
    pt_rect_t r = { 0, VIEW_Y, PT_PANEL_W, VIEW_H };
    return r;
}

void pt_view_span_x(int px, int *x0, int *x1) {
    if (px < 0) px = 0;
    if (px >= PT_PANEL_W) px = PT_PANEL_W - 1;
    int a = rnd(px, PT_WORLD_W, PT_PANEL_W);
    int b = rnd(px + 1, PT_WORLD_W, PT_PANEL_W) - 1;
    if (b < a) b = a;
    if (b > PT_WORLD_W - 1) b = PT_WORLD_W - 1;
    *x0 = a;
    *x1 = b;
}

void pt_view_span_y(int py, int *y0, int *y1) {
    int i = py - VIEW_Y;
    if (i < 0) i = 0;
    if (i >= VIEW_H) i = VIEW_H - 1;
    int a = rnd(i, PT_WORLD_H, VIEW_H);
    int b = rnd(i + 1, PT_WORLD_H, VIEW_H) - 1;
    if (b < a) b = a;
    if (b > PT_WORLD_H - 1) b = PT_WORLD_H - 1;
    *y0 = a;
    *y1 = b;
}

bool pt_panel_to_world(int px, int py, int *wx, int *wy) {
    if (px < 0 || px >= PT_PANEL_W) return false;
    if (py < VIEW_Y || py >= VIEW_Y + VIEW_H) return false;
    int x0, x1, y0, y1;
    pt_view_span_x(px, &x0, &x1);
    pt_view_span_y(py, &y0, &y1);
    *wx = (x0 + x1) / 2;
    *wy = (y0 + y1) / 2;
    return true;
}

void pt_world_to_panel(int wx, int wy, int *px, int *py) {
    if (wx < 0) wx = 0;
    if (wx >= PT_WORLD_W) wx = PT_WORLD_W - 1;
    if (wy < 0) wy = 0;
    if (wy >= PT_WORLD_H) wy = PT_WORLD_H - 1;
    *px = wx * PT_PANEL_W / PT_WORLD_W;
    *py = VIEW_Y + wy * VIEW_H / PT_WORLD_H;
    if (*px >= PT_PANEL_W) *px = PT_PANEL_W - 1;
    if (*py >= VIEW_Y + VIEW_H) *py = VIEW_Y + VIEW_H - 1;
}

uint16_t pt_sample(const uint16_t *fb, int stride, int px, int py) {
    int x0, x1, y0, y1;
    pt_view_span_x(px, &x0, &x1);
    pt_view_span_y(py, &y0, &y1);
    uint16_t a = fb[y0 * stride + x0], b = fb[y0 * stride + x1];
    uint16_t c = fb[y1 * stride + x0], d = fb[y1 * stride + x1];
    int r = ((a >> 11) + (b >> 11) + (c >> 11) + (d >> 11) + 2) >> 2;
    int g = (((a >> 5) & 63) + ((b >> 5) & 63) + ((c >> 5) & 63) + ((d >> 5) & 63) + 2) >> 2;
    int bl = ((a & 31) + (b & 31) + (c & 31) + (d & 31) + 2) >> 2;
    return (uint16_t)((r << 11) | (g << 5) | bl);
}

uint16_t pt_wire(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }
