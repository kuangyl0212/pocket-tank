#include "touch_port.h"
#include "pt_screen.h"
#include "ui_state.h"
#include "touch_ui.h"
#include "setup.h"
#include "esp_timer.h"

/* The companion App's synthetic panel tap (`ui touch <x> <y>`). The stub has
 * no touch chip, so this is the injection seam the real port's poll stands in
 * for: map the panel point to world space, then press -> one frame down ->
 * release, the same press/drag/tap sequence the touchhost feeds the common
 * engine. No hold/drag gesture. */
bool ui_port_panel_tap(tank_t *t, int panel_x, int panel_y) {
    int wx, wy;
    if (!pt_panel_to_world(panel_x, panel_y, &wx, &wy)) return false;
    if (setup_active()) { setup_touch(t, (float)wx, (float)wy, true); setup_touch(t, (float)wx, (float)wy, false); return true; }
    tank_touch_press(t);
    tank_touch_drag(t, (float)wx, (float)wy);   /* one frame, finger down */
    tank_touch_tap(t, (float)wx, (float)wy);    /* release: the synthetic tap */
    return true;
}

/* ---- the remote synthetic finger (`ui press` / `drag` / `release`) ----
 * The SuperMini has no touch chip; the phone's gestures arrive as these verbs.
 * The finger stays down between `press` and `release`, and touch_port_poll
 * re-streams it to the engine every frame, the way the FT3168 poll does on the
 * other boards. The semantic core lives in common/touch_ui.c so the same
 * press / hold / release classification runs in the host selftests. */
static touch_ui_t s_remote;
static bool s_finger;
static bool s_setup_finger;   /* the held finger belongs to a setup page: routes to setup_touch */
static float s_wx, s_wy;
static bool s_inited;
static int s_last_act;

static void ensure_init(void) {
    if (!s_inited) { touch_ui_init(&s_remote); s_inited = true; }
}

/* disconnect / power-on / new session: drop the remote finger and every core
 * state, so a finger held when the link dropped cannot keep feeding the engine
 * after reconnect (review I2). */
void ui_port_remote_reset(void) {
    if (s_setup_finger) { s_setup_finger = false; setup_touch_cancel(); }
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

static void remote_clock(void) {
    touch_ui_clock(&s_remote, (double)esp_timer_get_time() / 1e6);
}

bool ui_port_panel_press(tank_t *t, int panel_x, int panel_y) {
    int wx, wy;
    if (!pt_panel_to_world(panel_x, panel_y, &wx, &wy)) return false;
    if (setup_active()) { s_setup_finger = true; setup_touch(t, (float)wx, (float)wy, true); return true; }
    s_setup_finger = false;   /* a setup exit while the finger was held must not divert this release */
    ensure_init();
    remote_clock();
    touch_ui_begin(&s_remote, t, (float)wx, (float)wy);
    s_finger = true;
    s_wx = (float)wx; s_wy = (float)wy;
    return true;
}

bool ui_port_panel_drag(tank_t *t, int panel_x, int panel_y) {
    int wx, wy;
    if (!pt_panel_to_world(panel_x, panel_y, &wx, &wy)) return false;
    if (s_setup_finger) { setup_touch(t, (float)wx, (float)wy, true); return true; }
    if (!s_finger) return false;
    ensure_init();
    remote_clock();
    s_wx = (float)wx; s_wy = (float)wy;
    touch_ui_move(&s_remote, t, s_wx, s_wy);
    return true;
}

bool ui_port_panel_release(tank_t *t, int panel_x, int panel_y) {
    int wx, wy;
    if (!pt_panel_to_world(panel_x, panel_y, &wx, &wy)) return false;
    if (s_setup_finger) { s_setup_finger = false; setup_touch(t, (float)wx, (float)wy, false); return true; }
    if (!s_finger) return false;
    s_finger = false;
    ensure_init();
    remote_clock();
    s_last_act = touch_ui_end(&s_remote, t, (float)wx, (float)wy);
    return true;
}

bool ui_port_panel_knock(tank_t *t, int panel_x, int panel_y) {
    int wx, wy;
    if (!pt_panel_to_world(panel_x, panel_y, &wx, &wy)) return false;
    if (setup_active()) return true;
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

bool touch_port_init(void) { return false; }
bool touch_port_deep_sleep(void) { return false; }
void touch_port_poll(tank_t *t) {
    if (s_finger && !s_setup_finger) {
        remote_clock();
        touch_ui_move(&s_remote, t, s_wx, s_wy);
    }
    touch_ui_tick(&s_remote, t, (double)esp_timer_get_time() / 1e6);
}
int  touch_port_selected(void) { return touch_ui_selected(&s_remote); }
void touch_port_select(int fish, int64_t now_us) { (void)fish; (void)now_us; }
static bool s_ms;
bool touch_port_milestones(void) { return s_ms; }
void touch_port_show_milestones(bool on) { s_ms = on; }
void touch_port_set_inverted(bool inverted) { (void)inverted; }
void touch_port_set_quarter(int q) { (void)q; }
/* no glass to tap: the prompt can only be answered by the director */
static bool s_cf; static int s_cf_ans;
void touch_port_confirm_open(void) { s_cf = true; s_cf_ans = 0; }
void touch_port_confirm_open_page(int page) { (void)page; s_cf = true; s_cf_ans = 0; }
bool touch_port_confirm_answer(int ans) { if (!s_cf) return false; s_cf = false; s_cf_ans = ans == 2 || ans == 3 ? ans : ans > 0 ? 1 : -1; return true; }
bool touch_port_confirm_up(void) { return s_cf; }
bool touch_port_page_open(void) { return false; }   /* (the big screens' radio update waits for a bare tank; no glass here) */
float touch_port_confirm_frac(void) { return s_cf ? 1.0f : 0.0f; }
int  touch_port_confirm_take(void) { int a = s_cf_ans; s_cf_ans = 0; return a; }
bool touch_port_pressed_since(int64_t us) { (void)us; return false; }
/* no glass: there is never a finger on it (link_dev.c asks every tick) */
bool touch_port_finger(float *x, float *y) { (void)x; (void)y; return false; }
/* and a glass that cannot be touched cannot be locked, or hint at a way back */
void touch_port_set_touch_lock(bool on) { (void)on; }
bool touch_port_touch_lock(void) { return false; }
bool touch_port_lock_hint(void) { return false; }
static bool s_set;
bool touch_port_settings(void) { return s_set; }
void touch_port_show_settings(bool on) { s_set = on; }
void touch_port_settings_from_shelf(void) {}
bool touch_port_take_shelf_return(void) { return false; }
void touch_port_set_jelly(void (*cb)(float x, float y, bool down, double now)) { (void)cb; }
int  touch_port_take_setting(int *value) { (void)value; return 0; }
void touch_port_push_setting(int what, int value) { (void)what; (void)value; }
int  touch_port_open_advanced(void) { return 0; }
int  touch_port_take_adv(void) { return 0; }
static bool s_shop;
bool touch_port_shop(void) { return s_shop; }
void touch_port_show_shop(bool on) { s_shop = on; }
static bool s_coll;
bool touch_port_collection(void) { return s_coll; }
void touch_port_show_collection(bool on) { s_coll = on; }
int  touch_port_take_shop(void) { return 0; }
static bool s_bat;
void touch_port_set_pill(bool up) { (void)up; }
bool touch_port_battery(void) { return s_bat; }
void touch_port_show_battery(bool on) { s_bat = on; }
void touch_port_set_quiet(bool on) { (void)on; }
void touch_port_dismiss(void) { s_ms = false; s_bat = false; }
static bool s_upd;
bool touch_port_updates(void) { return s_upd; }
void touch_port_shelf_back(void) { }
void touch_port_show_updates(bool on) { s_upd = on; }
static bool s_shelf;
bool touch_port_shelf(void) { return s_shelf; }
void touch_port_show_shelf(bool on) { s_shelf = on; }
bool touch_port_take_shelf_tap(float *x, float *y, int64_t *press_us) { (void)x; (void)y; (void)press_us; return false; }
void touch_port_spend_press(void) { }
int  touch_port_take_update(void) { return 0; }
bool touch_port_read_raw(float *x, float *y) { (void)x; (void)y; return false; }
void touch_port_set_bias(int px) { (void)px; }
int  touch_port_bias(void) { return 0; }
void touch_port_set_log(bool on) { (void)on; }
void touch_port_set_lift(int ms, int said) { (void)ms; (void)said; }
int  touch_port_lift_ms(void) { return 0; }
bool touch_port_lift_said(void) { return false; }
void touch_port_set_mirror(int m) { (void)m; }
int  touch_port_mirror(void) { return 0; }
void touch_port_raw_seen(int *x0, int *x1, int *y0, int *y1) { *x0 = *y0 = 0; *x1 = *y1 = -1; }
