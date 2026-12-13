/*
 * companion_ports.c — environment-port stubs for the companion native build.
 *
 * The firmware `common/` code is platform-agnostic except for a small set of
 * ports: save/blob persistence, the side-by-side radio link, the shelf's
 * storage area, the Wi-Fi/net store, and the profiling clock. On the device
 * these are backed by NVS / ESP-NOW / the RTC; on the phone the companion
 * renders the tank only and never drives those paths, so they are linked as
 * no-ops returning the empty/false value. None of this replaces any renderer
 * function: render_tank itself is the real common/render.c, compiled unchanged.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#include "progression.h"
#include "shelf.h"
#include "link.h"
#include "update.h"

/* ---- persistence / clock / board identity (progression.h) ---- */

bool persist_port_load(void *buf, size_t max, size_t *got) {
    (void)buf; (void)max;
    if (got) *got = 0;
    return false;
}
bool persist_port_save(const void *buf, size_t len) { (void)buf; (void)len; return false; }
bool persist_port_erase(void) { return false; }
bool persist_port_blob_load(const char *key, void *buf, size_t max, size_t *got) {
    (void)key; (void)buf; (void)max;
    if (got) *got = 0;
    return false;
}
bool persist_port_blob_save(const char *key, const void *buf, size_t len) { (void)key; (void)buf; (void)len; return false; }
bool persist_port_blob_forget(const char *key) { (void)key; return false; }
bool persist_port_forget(void) { return false; }
bool persist_port_rescue_erase(void) { return false; }

int64_t clock_port_now_unix(void) { return 0; }
const char *version_port_string(void) { return "companion"; }
const char *board_port_hw(void) { return NULL; }

/* ---- shelf storage area (shelf.h) ---- */

size_t shelf_port_size(void) { return 0; }
bool shelf_port_read(uint32_t off, void *buf, size_t n) { (void)off; (void)buf; (void)n; return false; }
bool shelf_port_write(uint32_t off, const void *buf, size_t n) { (void)off; (void)buf; (void)n; return false; }
bool shelf_port_erase(uint32_t off, size_t n) { (void)off; (void)n; return false; }
bool shelf_port_frame_get(const char *key, void *buf, size_t max, size_t *got) {
    (void)key; (void)buf; (void)max;
    if (got) *got = 0;
    return false;
}
bool shelf_port_frame_set(const char *key, const void *buf, size_t n) { (void)key; (void)buf; (void)n; return false; }
bool shelf_port_frame_del(const char *key) { (void)key; return false; }

/* ---- net store (update.h) ---- */

bool net_port_creds_forget(void) { return false; }

/* ---- profiling clock (render.c / tank.c extern) ---- */

int64_t esp_timer_get_time(void) { return 0; }

/* ---- side-by-side link engine (link.h): no neighbor on the phone ---- */

bool    link_door_open(const link_t *L, link_edge_t e) { (void)L; (void)e; return false; }
uint32_t link_neighbor(const link_t *L, link_edge_t e) { (void)L; (void)e; return 0; }
void     link_offer(link_t *L, link_edge_t e, const passport_t *pp, float depth, float heading, float speed) {
    (void)L; (void)e; (void)pp; (void)depth; (void)heading; (void)speed;
}
bool     link_cross(link_t *L, uint32_t uid) { (void)L; (void)uid; return false; }
void     link_leaving(link_t *L, uint32_t uid, const passport_t *pp, float depth, float heading, float speed) {
    (void)L; (void)uid; (void)pp; (void)depth; (void)heading; (void)speed;
}
void     link_deny(link_t *L, uint32_t uid, uint32_t ms) { (void)L; (void)uid; (void)ms; }
void     link_fry_ask(link_t *L, uint32_t parent_uid) { (void)L; (void)parent_uid; }
void     link_fry_off(link_t *L, uint32_t parent_uid) { (void)L; (void)parent_uid; }
void     link_fry_peek(link_t *L, uint32_t parent_uid) { (void)L; (void)parent_uid; }
bool     link_fry_give(link_t *L, uint32_t parent_uid, const passport_t *fry, const link_kin_t *other) {
    (void)L; (void)parent_uid; (void)fry; (void)other; return false;
}
bool     link_accepted(const link_t *L, uint32_t uid, link_edge_t e) { (void)L; (void)uid; (void)e; return false; }
bool     link_is_away(const link_t *L, uint32_t uid) { (void)L; (void)uid; return false; }
int      link_visitors_coming(const link_t *L) { (void)L; return 0; }
int      link_badge(const link_t *L) { (void)L; return 0; }
int      link_peer_badge(const link_t *L, uint32_t tank) { (void)L; (void)tank; return -1; }
bool     link_give_refuse(link_t *L, uint32_t uid, uint32_t nonce, int reason) { (void)L; (void)uid; (void)nonce; (void)reason; return false; }
void     link_give_forget(link_t *L, uint32_t uid, uint32_t nonce) { (void)L; (void)uid; (void)nonce; }
bool     link_give(link_t *L, link_edge_t e, const passport_t *pp) { (void)L; (void)e; (void)pp; return false; }
void     link_give_cancel(link_t *L, uint32_t uid) { (void)L; (void)uid; }
bool     link_give_answer(link_t *L, uint32_t uid, uint32_t nonce, bool yes) { (void)L; (void)uid; (void)nonce; (void)yes; return false; }
void     link_give_done(link_t *L, uint32_t uid, uint32_t nonce, const passport_t *pp) { (void)L; (void)uid; (void)nonce; (void)pp; }
bool     link_give_keep(link_t *L, uint32_t uid, uint32_t nonce) { (void)L; (void)uid; (void)nonce; return false; }
bool     link_peer_heard(const link_t *L, uint32_t tank, uint32_t within_ms) { (void)L; (void)tank; (void)within_ms; return false; }
void     link_give_alive(link_t *L, uint32_t uid, uint32_t nonce) { (void)L; (void)uid; (void)nonce; }
void     link_give_resume_out(link_t *L, uint32_t peer, uint32_t uid, uint32_t nonce, const passport_t *pp) {
    (void)L; (void)peer; (void)uid; (void)nonce; (void)pp;
}
void     link_give_resume_in(link_t *L, uint32_t from, uint32_t uid, uint32_t nonce, const passport_t *pp) {
    (void)L; (void)from; (void)uid; (void)nonce; (void)pp;
}
uint32_t link_give_nonce(const link_t *L, uint32_t uid) { (void)L; (void)uid; return 0; }
int      link_away_edge(const link_t *L, uint32_t uid) { (void)L; (void)uid; return -1; }
bool     link_peer_sd(const link_t *L, uint32_t tank) { (void)L; (void)tank; return false; }
bool     link_sd_send(link_t *L, uint32_t peer, uint32_t nonce, int amount) { (void)L; (void)peer; (void)nonce; (void)amount; return false; }
void     link_sd_answer(link_t *L, uint32_t peer, uint32_t nonce, int verdict) { (void)L; (void)peer; (void)nonce; (void)verdict; }
void     link_sd_forget(link_t *L, uint32_t nonce) { (void)L; (void)nonce; }
bool     link_swap_send(link_t *L, uint32_t peer, int kind, uint32_t sid, uint32_t uid, int reason, const passport_t *pp) {
    (void)L; (void)peer; (void)kind; (void)sid; (void)uid; (void)reason; (void)pp; return false;
}
bool     link_peer_swap(const link_t *L, uint32_t tank) { (void)L; (void)tank; return false; }
uint32_t link_peer_release(const link_t *L, uint32_t tank) { (void)L; (void)tank; return 0; }
bool     link_peer_full(const link_t *L, uint32_t tank) { (void)L; (void)tank; return false; }
bool     link_swap_outward(const link_t *L, uint32_t uid) { (void)L; (void)uid; return false; }
uint32_t link_swap_away_peer(const link_t *L, uint32_t uid) { (void)L; (void)uid; return 0; }
void     link_swap_poof(link_t *L, uint32_t uid, uint32_t home) { (void)L; (void)uid; (void)home; }
void     link_swap_let_go(link_t *L, uint32_t uid) { (void)L; (void)uid; }
void     link_swap_settle(link_t *L, uint32_t uid, uint32_t home) { (void)L; (void)uid; (void)home; }
uint32_t link_now(const link_t *L) { (void)L; return 0; }
