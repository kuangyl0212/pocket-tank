/* ui_port_sim.c -- host twin of the device touch-port seam (ui_state.h).
 *
 * The SuperMini board has no touch chip; its synthetic App tap enters the tank
 * through this same port seam. On the host the seam maps the 240 x 240 panel
 * point to the square world with pt_panel_to_world and performs one synthetic
 * press: held a single frame, then released - the same press/drag/tap sequence
 * the panel's own touch port feeds the common engine. No hold/drag gesture here.
 */
#include "ui_state.h"
#include "pt_screen.h"

bool ui_port_panel_tap(tank_t *t, int panel_x, int panel_y) {
    int wx, wy;
    if (!pt_panel_to_world(panel_x, panel_y, &wx, &wy)) return false;
    tank_touch_press(t);
    tank_touch_drag(t, (float)wx, (float)wy);   /* one frame, finger down */
    tank_touch_tap(t, (float)wx, (float)wy);    /* release: the synthetic tap */
    return true;
}
