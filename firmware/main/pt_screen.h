/* pt_screen.h — the 240x240 ST7789 port's geometry, pure and host-testable.
 *
 * The tank renders its native world (common/render.c is untouched); this port
 * presents it on a 240 x 240 panel, fitted to the panel's full width.
 *
 *   TANK_240SQ (the SuperMini companion build): the straight 448 x 448 square
 *   world — same scale both axes, 240 / 448 = 0.5357..., the view fills the
 *   whole panel (240 x 240, y 0), no letterbox bars.
 *   otherwise: the 448 x 368 landscape world, fitted to the full width and
 *   centred vertically — view 240 x 197 at y 21 (22 rows below: the bars).
 *
 * One scale, bars or not, a 2x2 box filter; the source spans are computed
 * exactly so every world column and row is used once: no gaps, no doubled lines.
 */
#ifndef PT_SCREEN_H
#define PT_SCREEN_H

#include <stdint.h>
#include <stdbool.h>

#define PT_PANEL_W 240
#define PT_PANEL_H 240
#define PT_WORLD_W 448      /* the tank's world, common/tank.h for a pocket board */
#ifdef TANK_240SQ
#define PT_WORLD_H 448      /* the straight square world */
#else
#define PT_WORLD_H 368
#endif

typedef struct { int x, y, w, h; } pt_rect_t;   /* panel px, y down */

/* the fitted, centred view on the panel */
pt_rect_t pt_view_rect(void);

/* the world columns / rows a panel column / row shows, inclusive */
void pt_view_span_x(int px, int *x0, int *x1);
void pt_view_span_y(int py, int *y0, int *y1);

/* panel pixel -> the world pixel it shows (false in the letterbox bars) */
bool pt_panel_to_world(int px, int py, int *wx, int *wy);
/* world pixel -> the panel pixel that shows it (clamped into the view) */
void pt_world_to_panel(int wx, int wy, int *px, int *py);

/* the box filter: the 2x2 corners of the panel pixel's span, averaged per
 * channel (native RGB565); then the byte order the panel's wire wants */
uint16_t pt_sample(const uint16_t *fb, int stride, int px, int py);
uint16_t pt_wire(uint16_t v);

#endif
