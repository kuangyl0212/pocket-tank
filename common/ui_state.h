/* ui_state.h -- Task 6: the board's half of the companion App pages.
 *
 * The phone owns every page (setup wizard, shop, settings, fish card); the
 * board's panel shows the tank only (common/companion_ui.h). This layer reads
 * the running tank's own state machines and writes compact JSON snapshots the
 * App renders from, and applies the App's actions back through the existing
 * wallet / setup / progression / settings / shelf APIs. It draws no pixels
 * and invents no economy rules: every value here is one the tank already has.
 *
 * Framing on the NUS link (see docs/ui-protocol.md):
 *   query   `ui setup | ui shop | ui settings | ui card <slot>`
 *   action  `ui setup begin|begin place <id>|back|next|pick <n>|name <text>|color <n>`
 *           `ui buy <id>`  `ui buy fry <k> | lab | breed`  `ui bg buy|use <bg>`
 *           `ui breed pair <a> <b>`  `ui breed unpair`
 *           `ui shop sell|shelve <id>`  `ui set <key> <value>`  `ui sell <slot>`
 *           `ui feed`  `ui clean`  `ui touch <x> <y>`
 *   reply   `UI|<which>|<json>`     (`which` = setup|shop|settings|card|tank)
 *           `UI|err|<code>`        (`code` = the ui_err_token below)
 *
 * The JSON is compact, NUL terminated, holds no floating point, and never
 * exceeds UI_RESP_CAP bytes. Multibyte text (a Chinese fish name) rides as
 * UTF-8 bytes, passed through unchanged; the writer escapes only `"`, `\` and
 * control characters.
 */
#ifndef POCKET_TANK_UI_STATE_H
#define POCKET_TANK_UI_STATE_H

#include "tank.h"
#include <stddef.h>

/* the four App-owned pages, plus the live tank (the target of feed / clean) */
enum {
    UI_PAGE_SETUP = 0,
    UI_PAGE_SHOP,
    UI_PAGE_SETTINGS,
    UI_PAGE_CARD,
    UI_PAGE_TANK,
    UI_PAGE_N
};

/* action result codes. The stable token the App matches on is ui_err_token();
 * a rejected action leaves the tank whole: it never half-applies. */
enum {
    UI_OK = 0,
    UI_ERR_BAD_CMD,   /* unknown command, or a missing required argument */
    UI_ERR_BAD_ARG,   /* bad slot / item id / setting key or value */
    UI_ERR_SHORT,     /* not enough sand dollars */
    UI_ERR_NOT_OWNED, /* nothing sellable in that slot */
    UI_ERR_BUSY,      /* no setup flow up for that wizard action */
    UI_ERR_BIG,       /* the snapshot did not fit the 2 KB envelope */
    UI_ERR_FULL       /* the water is at the critter cap: PUT BACK refused */
};

#define UI_RESP_CAP 2048  /* per-response JSON ceiling (bytes, NUL excluded) */

/* compact JSON snapshot of a page. `slot` is read by UI_PAGE_CARD only.
 * On UI_OK `out` holds a closed, NUL-terminated JSON object that fits `cap`.
 * On UI_ERR_BIG the snapshot would not fit: `out` holds no partial body
 * (NUL terminated), and the caller replies `UI|err|big`. */
int ui_state_json(char *out, size_t cap, int which);
int ui_state_json_slot(char *out, size_t cap, int which, int slot);

/* Dispatch one `ui <rest>` line: a query (`setup` / `shop` / `settings` /
 * `card [slot]`) or an action. On UI_OK `out` holds the refreshed page JSON and
 * `*page` names which page it is. On rejection returns the code, sets
 * `*err` = the code, and leaves `out` untouched. */
int ui_state_dispatch(tank_t *t, const char *rest, char *out, size_t cap,
                     int *page, int *err);

/* Bind the running tank the snapshots read and the actions write. The dispatch
 * glue (NUS bridge) binds the tank once per frame; direct ui_state_json callers
 * must bind first. */
void ui_state_bind(tank_t *t);

/* A tap from the companion App on the 240 x 240 panel (`ui touch <x> <y>`):
 * the port maps the panel point to tank world space and performs one synthetic
 * press on the live tank - held a single frame, then released through the same
 * touch path the panel's own chip feeds. False when the point is off the glass.
 * Implemented per port (device: the touch-port seam; host: the sim twin). */
bool ui_port_panel_tap(tank_t *t, int panel_x, int panel_y);

/* The synthetic remote finger (`ui press` / `drag` / `release`): unlike the
 * one-shot tap, the finger stays down between the verbs; every frame it streams
 * to the engine the same way the panel's own chip does. `press` begins the
 * finger, `drag` moves it, `release` classifies the lift and ends it.
 * Coordinates are panel integers 0..239; false = off the glass. */
bool ui_port_panel_press(tank_t *t, int panel_x, int panel_y);
bool ui_port_panel_drag(tank_t *t, int panel_x, int panel_y);
bool ui_port_panel_release(tank_t *t, int panel_x, int panel_y);
/* `ui knock`: a straight water tap - feed / light burst / startle judged by
 * tank_touch_tap; no card, fish or critter hit-test. */
bool ui_port_panel_knock(tank_t *t, int panel_x, int panel_y);
/* `ui startle`: the App-classified three-tap spook at the mapped panel point;
 * the board never judges the burst itself. */
bool ui_port_panel_startle(tank_t *t, int panel_x, int panel_y);
/* `ui card`: card buttons only. Returns a TOUCH_UI_* action code, or
 * TOUCH_UI_NONE when nothing was hit. */
int  ui_port_panel_card(tank_t *t, int panel_x, int panel_y);
/* `ui tool`: pick up / put back a tool. TOOL_HAND / TOOL_SPONGE / TOOL_SCISSORS. */
bool ui_port_set_tool(tank_t *t, int tool);
/* the card currently open (-1 none), for the evt ui state line. */
int  ui_port_selected_card(void);

/* Device-setting port: the board's own saved settings (gfx quality level,
 * vignette on/off) live in NVS on the device, in a memory twin on the host.
 * Known keys: "gfx" (1..RENDER_GFX_HIGH), "vigoff" (0 = vignette on, 1 = off).
 * get: stored byte 0..255, -1 for an unknown key. set: 0 ok, -1 refused;
 * the value is validated before any NVS / twin write, so a refused call leaves
 * the stored setting whole. Implemented per port (device: ui_port_device.c;
 * host: persist_port_sim.c). */
int  ui_port_device_get(const char *key);
int  ui_port_device_set(const char *key, int value);
/* drop the remote finger and every core-held state: called on link disconnect,
 * power-on and a new session so a finger held at drop does not feed the engine
 * after reconnect. */
void ui_port_remote_reset(void);
/* the action code from the most recent press/drag/release/tap/knock, consumed
 * on read (returns TOUCH_UI_NONE once taken). */
int  ui_port_take_action(void);

/* `which` token in the reply framing: setup | shop | settings | card | tank. */
const char *ui_page_name(int which);
/* stable error token: bad_cmd | bad_arg | short | not_owned | busy | big | full. */
const char *ui_err_token(int code);

#endif
