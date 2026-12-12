/* ui_port_sim.c -- host twin of the device touch-port seam (ui_state.h).
 *
 * The SuperMini board has no touch chip; its synthetic App tap enters the tank
 * through this same port seam. On the host the seam maps the 240 x 240 panel
 * point to the square world with pt_panel_to_world and performs one synthetic
 * press: held a single frame, then released - the same press/drag/tap sequence
 * the panel's own touch port feeds the common engine. The remote finger verbs
 * (press / drag / release) are mirrored against the same common core.
 */
#include "ui_state.h"
#include "pt_screen.h"
#include "touch_ui.h"

bool ui_port_panel_tap(tank_t *t, int panel_x, int panel_y) {
    int wx, wy;
    if (!pt_panel_to_world(panel_x, panel_y, &wx, &wy)) return false;
    tank_touch_press(t);
    tank_touch_drag(t, (float)wx, (float)wy);   /* one frame, finger down */
    tank_touch_tap(t, (float)wx, (float)wy);    /* release: the synthetic tap */
    return true;
}

/* ---- the remote synthetic finger (host twin) ---- */
static touch_ui_t s_remote;
static bool s_finger;
static float s_wx, s_wy;
static bool s_inited;
static int s_last_act;

static void ensure_init(void) {
    if (!s_inited) { touch_ui_init(&s_remote); s_inited = true; }
}

void ui_port_remote_reset(void) {
    touch_ui_reset(&s_remote);
    s_finger = false;
    s_wx = s_wy = 0.0f;
    s_last_act = TOUCH_UI_NONE;
}

int ui_port_take_action(void) {
    int a = s_last_act;
    s_last_act = TOUCH_UI_NONE;
    return a;
}

bool ui_port_panel_press(tank_t *t, int panel_x, int panel_y) {
    int wx, wy;
    if (!pt_panel_to_world(panel_x, panel_y, &wx, &wy)) return false;
    ensure_init();
    touch_ui_begin(&s_remote, t, (float)wx, (float)wy);
    s_finger = true;
    s_wx = (float)wx; s_wy = (float)wy;
    return true;
}

bool ui_port_panel_drag(tank_t *t, int panel_x, int panel_y) {
    int wx, wy;
    if (!pt_panel_to_world(panel_x, panel_y, &wx, &wy)) return false;
    if (!s_finger) return false;
    ensure_init();
    s_wx = (float)wx; s_wy = (float)wy;
    touch_ui_move(&s_remote, t, s_wx, s_wy);
    return true;
}

bool ui_port_panel_release(tank_t *t, int panel_x, int panel_y) {
    int wx, wy;
    if (!pt_panel_to_world(panel_x, panel_y, &wx, &wy)) return false;
    if (!s_finger) return false;
    s_finger = false;
    ensure_init();
    s_last_act = touch_ui_end(&s_remote, t, (float)wx, (float)wy);
    return true;
}

bool ui_port_panel_knock(tank_t *t, int panel_x, int panel_y) {
    int wx, wy;
    if (!pt_panel_to_world(panel_x, panel_y, &wx, &wy)) return false;
    ensure_init();
    s_last_act = touch_ui_knock(&s_remote, t, (float)wx, (float)wy);
    return true;
}

bool ui_port_panel_startle(tank_t *t, int panel_x, int panel_y) {
    int wx, wy;
    if (!pt_panel_to_world(panel_x, panel_y, &wx, &wy)) return false;
    tank_startle_at(t, (float)wx, (float)wy);
    return true;
}

int ui_port_panel_card(tank_t *t, int panel_x, int panel_y) {
    int wx, wy;
    if (!pt_panel_to_world(panel_x, panel_y, &wx, &wy)) return TOUCH_UI_NONE;
    ensure_init();
    return touch_ui_card_button(&s_remote, t, (float)wx, (float)wy);
}

bool ui_port_set_tool(tank_t *t, int tool) {
    tank_set_tool(t, tool);
    return true;
}

int ui_port_selected_card(void) { ensure_init(); return touch_ui_selected(&s_remote); }
