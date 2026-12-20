/* ble_bridge.c — the companion app's GATT console bridge (Task A5).
 *
 * Services (pinned by the plan):
 *   NUS  6E400001-B5A3-F393-E0A9-E50E24DCCA9E
 *     cmd 6E400002-...  WRITE | WRITE_NO_RSP   -> ble_line (tank task drains)
 *     out 6E400003-...  NOTIFY                 <- reply lines (the log tee)
 *   STAT 6E400005-B5A3-F393-E0A9-E50E24DCCA9E
 *     stat 6E400006-... READ | NOTIFY, 1 Hz    <- {"f":..,"hu":..,...}
 *   SCENE 6E400007-B5A3-F393-E0A9-E50E24DCCA9E (Task E1, binary, little-endian)
 *     scene 6E400008-... NOTIFY: 'M' ~10 Hz motion, 'S' 1 Hz slow snapshot (ble_scene.h pins the layout)
 *
 * Threading: NimBLE host task runs the GATT callbacks; the tank task runs
 * ble_bridge_poll. The two meet only in ble_line (guarded) and the reply
 * queue (guarded). Replies are captured with an esp_log_set_vprintf tee:
 * lines tagged "director" or "pocket-tank" are forwarded to the queue and
 * everything still goes to the real vprintf, so the serial console and the
 * boot log are untouched.
 */
#include "ble_bridge.h"
#include "board_identity.h"

#include "audio_port.h"
#include "sounds.h"
#include "ble_event.h"
#include "ble_line.h"
#include "ble_scene.h"
#include "ble_stat.h"
#include "ble_tank.h"
#include "brightness.h"
#include "director.h"
#include "notice.h"
#include "progression.h"
#include "render.h"
#include "setup.h"
#include "octopus.h"
#include "ui_state.h"
#include "touch_port.h"
#include "net_remote.h"

/* Provided by the NimBLE config store (store/config); no public header exposes
 * the init entry, matching the upstream NimBLE peripheral examples. */
void ble_store_config_init(void);

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

static const char *TAG = "pocket-tank";

#define BLE_BRIDGE_SLOTS 8      /* reply lines waiting for a notify; a fuller burst drops the oldest */
/* one reply line: the UI page snapshots are JSON up to UI_RESP_CAP bytes
 * (docs/ui-protocol.md); the old director log rows run ~250 chars. */
#define BLE_BRIDGE_CAP (UI_RESP_CAP + 96)

static const ble_uuid128_t nus_svc_uuid =
    BLE_UUID128_INIT(0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x01, 0x00, 0x40, 0x6e);
static const ble_uuid128_t cmd_chr_uuid =
    BLE_UUID128_INIT(0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x02, 0x00, 0x40, 0x6e);
static const ble_uuid128_t out_chr_uuid =
    BLE_UUID128_INIT(0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x03, 0x00, 0x40, 0x6e);
static const ble_uuid128_t stat_svc_uuid =
    BLE_UUID128_INIT(0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x05, 0x00, 0x40, 0x6e);
static const ble_uuid128_t stat_chr_uuid =
    BLE_UUID128_INIT(0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x06, 0x00, 0x40, 0x6e);
/* SCENE (Task E1): binary scene-mirror frames - motion 'M' ~10 Hz, slow 'S' 1 Hz */
static const ble_uuid128_t scene_svc_uuid =
    BLE_UUID128_INIT(0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x07, 0x00, 0x40, 0x6e);
static const ble_uuid128_t scene_chr_uuid =
    BLE_UUID128_INIT(0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x08, 0x00, 0x40, 0x6e);
/* TANK (Task 3): the real tank state, PTK1 frames at 15 Hz (6e40000c / 6e40000d) */
static const ble_uuid128_t tank_svc_uuid =
    BLE_UUID128_INIT(0xfb, 0x34, 0x9b, 0x5f, 0x80, 0x00, 0x00, 0x80, 0x00, 0x10, 0x00, 0x00, 0x0c, 0x00, 0x40, 0x6e);
static const ble_uuid128_t tank_chr_uuid =
    BLE_UUID128_INIT(0xfb, 0x34, 0x9b, 0x5f, 0x80, 0x00, 0x00, 0x80, 0x00, 0x10, 0x00, 0x00, 0x0d, 0x00, 0x40, 0x6e);
/* EVT (Task 2): event lines - sand-dollar awards and notice snapshots (6e40000e / 6e40000f) */
static const ble_uuid128_t evt_svc_uuid =
    BLE_UUID128_INIT(0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x0e, 0x00, 0x40, 0x6e);
static const ble_uuid128_t evt_chr_uuid =
    BLE_UUID128_INIT(0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x0f, 0x00, 0x40, 0x6e);

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static int64_t  s_conn_start_us;   /* when the current link came up, for the "link down after <ms>" log */
static bool s_out_notify, s_stat_notify, s_scene_notify, s_tank_notify, s_evt_notify;
static uint16_t s_out_handle, s_stat_handle, s_scene_handle, s_tank_handle, s_evt_handle;
static ble_event_notice_state_t s_evt_notice;   /* EVT notice heartbeat state; cleared on (re)subscribe / disconnect / start */
static ble_event_ui_state_t s_evt_ui;           /* EVT ui snapshot heartbeat state (Task F1 commit 2) */
static char s_last_stat[192];
static int s_frames;
static int64_t s_stat_last;
static int64_t s_scene_motion_last, s_scene_slow_last;
static uint8_t s_motion_buf[4 + N_FISH_MAX * SCENE_FISH_REC + MAX_FOOD * SCENE_PELLET_REC];
static uint8_t s_slow_buf[SCENE_SLOW_HEAD + N_FISH_MAX * SCENE_FISH_LOOK_REC + 11];
static bool s_out_dropped;   /* the reply queue overflowed since the last poll */

/* The tank task's `ui` exchange scratch: one reply can be a full page snapshot
 * (UI_RESP_CAP bytes) and the framed line adds a header. Kept OFF the stack:
 * the tank task's stack (TANK_STACK 12288 B) overflows on the deepest path —
 * the fish lab's POUR IT IN (setup_touch -> lab_pour -> progression_lab_pour ->
 * progression_save -> save_tank, whose save_t alone is 2.4 KB) — when these
 * buffers sat on it: "A stack overflow in task tank has been detected"
 * (2026-12-20, 0046 firmware). Only bridge_ui / ble_bridge_poll touch them,
 * both on the tank task (ble_bridge.h: "once per frame, tank task"). */
static char s_ui_out[UI_RESP_CAP + 1];
static char s_ui_line[UI_RESP_CAP + 96];
static char s_poll_line[256];
static char s_poll_reply[BLE_BRIDGE_CAP];

static void ble_bridge_sound_cb(int cue, int pitch_q8, bool start);   /* cue observer (defined below) */

/* ---- the reply queue (tee pushes from any task; poll drains on the tank task) ---- */
static char s_q[BLE_BRIDGE_SLOTS][BLE_BRIDGE_CAP];
static int s_qlen[BLE_BRIDGE_SLOTS];
static int s_head, s_count;

static void q_push(const char *line, int n) {
    if (net_remote_active()) net_remote_reply(line, n);   /* dual-send: do NOT return; the BLE queue still takes the line */
    portENTER_CRITICAL(&s_mux);
    if (s_count == BLE_BRIDGE_SLOTS) {           /* drop-oldest: never block, never grow */
        s_head = (s_head + 1) % BLE_BRIDGE_SLOTS;
        s_count--;
        s_out_dropped = true;
    }
    int s = (s_head + s_count) % BLE_BRIDGE_SLOTS;
    s_qlen[s] = n < BLE_BRIDGE_CAP ? n : BLE_BRIDGE_CAP - 1;
    memcpy(s_q[s], line, (size_t)s_qlen[s]);
    s_q[s][s_qlen[s]] = '\0';
    s_count++;
    portEXIT_CRITICAL(&s_mux);
}

/* ---- the log tee: director / pocket-tank lines reach the app, everything reaches serial ---- */
static vprintf_like_t s_orig_vprintf;

static int tee_vprintf(const char *fmt, va_list ap) {
    char tmp[512];
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    if (s_orig_vprintf) s_orig_vprintf(fmt, ap);                 /* the serial log is untouched */
    if (n > 0 && (strstr(tmp, ") director: ") || strstr(tmp, ") pocket-tank: ")))
        q_push(tmp, n);                                          /* ESP_LOG lines arrive whole, newline included */
    return n;
}

/* ---- notify helpers (tank task only) ---- */
static void notify_handle(uint16_t handle, const char *s, int n) {
    if (s_conn == BLE_HS_CONN_HANDLE_NONE) return;
    int mtu = ble_att_mtu(s_conn);
    int chunk = mtu > 3 ? mtu - 3 : 20;
    for (int off = 0; off < n; off += chunk) {
        int len = n - off < chunk ? n - off : chunk;
        struct os_mbuf *om = ble_hs_mbuf_from_flat(s + off, len);
        if (!om) return;   /* no wait here: the chunk retry lives in ble_tank's send_chunk */
        if (ble_gatts_notify_custom(s_conn, handle, om) != 0) return;
    }
}

/* TCP-companion routing: the Wi-Fi link carries STAT / EVT JSON over the shared
 * LINE stream, so the App router needs the same prefix the BLE characteristic
 * UUIDs gave for free. BLE keeps the bare payload on its own STAT/EVT handle;
 * these only prepend the wire prefix on the TCP branch. net_remote_reply strips
 * any trailing newline itself. */
static void remote_stat_reply(const char *json) {
    char line[192];
    int n = snprintf(line, sizeof line, "STAT|%s\n", json);
    if (n > 0) net_remote_reply(line, n);
}
static void remote_evt_reply(const char *line, int len) {
    char buf[BLE_BRIDGE_CAP];
    int n = snprintf(buf, sizeof buf, "EVT|%.*s", len, line);
    if (n > 0) net_remote_reply(buf, n);
}

/* ---- GATT ---- */
static int cmd_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn; (void)attr; (void)arg;
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        portENTER_CRITICAL(&s_mux);
        ble_line_feed(ctxt->om->om_data, ctxt->om->om_len);
        portEXIT_CRITICAL(&s_mux);
    }
    return 0;
}

static int out_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn; (void)attr; (void)arg; (void)ctxt;
    return 0;                                                    /* notify-only */
}

static int stat_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn; (void)attr; (void)arg;
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR)
        os_mbuf_append(ctxt->om, s_last_stat, strlen(s_last_stat));
    return 0;
}

static const struct ble_gatt_svc_def gatt_svcs[] = {
    { .type = BLE_GATT_SVC_TYPE_PRIMARY,
      .uuid = &nus_svc_uuid.u,
      .characteristics = (struct ble_gatt_chr_def[]) {
          { .uuid = &cmd_chr_uuid.u, .access_cb = cmd_access,
            .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP },
          { .uuid = &out_chr_uuid.u, .access_cb = out_access,
            .flags = BLE_GATT_CHR_F_NOTIFY, .val_handle = &s_out_handle },
          { 0 } } },
    { .type = BLE_GATT_SVC_TYPE_PRIMARY,
      .uuid = &stat_svc_uuid.u,
      .characteristics = (struct ble_gatt_chr_def[]) {
          { .uuid = &stat_chr_uuid.u, .access_cb = stat_access,
            .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY, .val_handle = &s_stat_handle },
          { 0 } } },
    { .type = BLE_GATT_SVC_TYPE_PRIMARY,
      .uuid = &scene_svc_uuid.u,
      .characteristics = (struct ble_gatt_chr_def[]) {
          { .uuid = &scene_chr_uuid.u, .access_cb = out_access,   /* notify-only: same empty read path */
            .flags = BLE_GATT_CHR_F_NOTIFY, .val_handle = &s_scene_handle },
          { 0 } } },
    { .type = BLE_GATT_SVC_TYPE_PRIMARY,
      .uuid = &tank_svc_uuid.u,
      .characteristics = (struct ble_gatt_chr_def[]) {
          { .uuid = &tank_chr_uuid.u, .access_cb = out_access,    /* notify-only: PTK1 snapshot chunks */
            .flags = BLE_GATT_CHR_F_NOTIFY, .val_handle = &s_tank_handle },
          { 0 } } },
    { .type = BLE_GATT_SVC_TYPE_PRIMARY,
      .uuid = &evt_svc_uuid.u,
      .characteristics = (struct ble_gatt_chr_def[]) {
          { .uuid = &evt_chr_uuid.u, .access_cb = out_access,    /* notify-only: sd / nt / nx event lines */
            .flags = BLE_GATT_CHR_F_NOTIFY, .val_handle = &s_evt_handle },
          { 0 } } },
    { 0 },
};

/* ---- GAP ---- */
static void adv_start(void);

static int gap_event(struct ble_gap_event *event, void *arg) {
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT: {
        uint16_t new_handle = event->connect.conn_handle;
        /* one link at a time: a second peer must not land on top of a stale handle */
        if (s_conn != BLE_HS_CONN_HANDLE_NONE && s_conn != new_handle) {
            ESP_LOGW(TAG, "ble: dropping stale link %d for new connection %d", s_conn, new_handle);
            ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
        }
        s_conn = new_handle;
        s_conn_start_us = esp_timer_get_time();
        portENTER_CRITICAL(&s_mux); ble_line_reset(); portEXIT_CRITICAL(&s_mux);   /* no half lines across connects */
        /* 15-30 ms interval class, 4 s supervision timeout (units: 1.25 ms / 10 ms) */
        struct ble_gap_upd_params params = {
            .itvl_min = 12, .itvl_max = 24, .latency = 0,
            .supervision_timeout = 400, .min_ce_len = 0, .max_ce_len = 0,
        };
        ble_gap_update_params(s_conn, &params);
        ESP_LOGI(TAG, "link up mtu %d", ble_att_mtu(s_conn));
        break;
    }
    case BLE_GAP_EVENT_DISCONNECT: {
        uint16_t dh = event->disconnect.conn.conn_handle;
        int64_t held_ms = s_conn_start_us ? (esp_timer_get_time() - s_conn_start_us) / 1000 : 0;
        ESP_LOGI(TAG, "link down after %lld ms (reason %d)", (long long)held_ms, event->disconnect.reason);
        /* a stale link's late disconnect must not wipe the live link's bookkeeping */
        if (dh == s_conn) {
            s_conn = BLE_HS_CONN_HANDLE_NONE;
            s_out_notify = s_stat_notify = s_scene_notify = s_tank_notify = s_evt_notify = false;
            memset(&s_evt_notice, 0, sizeof s_evt_notice);   /* a later subscriber gets a fresh notice snapshot */
            memset(&s_evt_ui, 0, sizeof s_evt_ui);
            ui_port_remote_reset();                          /* drop a finger held at drop (review I2) */
        }
        portENTER_CRITICAL(&s_mux); ble_line_reset(); portEXIT_CRITICAL(&s_mux);
        adv_start();                                               /* keep serving */
        break;
    }
    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "link mtu %d", event->mtu.value);
        break;
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == s_out_handle) s_out_notify = event->subscribe.cur_notify != 0;
        if (event->subscribe.attr_handle == s_stat_handle) s_stat_notify = event->subscribe.cur_notify != 0;
        if (event->subscribe.attr_handle == s_scene_handle) { s_scene_notify = event->subscribe.cur_notify != 0;
            s_scene_motion_last = s_scene_slow_last = 0; }          /* a fresh subscriber gets both frames at once */
        if (event->subscribe.attr_handle == s_tank_handle) s_tank_notify = event->subscribe.cur_notify != 0;
        if (event->subscribe.attr_handle == s_evt_handle) {
            s_evt_notify = event->subscribe.cur_notify != 0;
            memset(&s_evt_notice, 0, sizeof s_evt_notice);   /* re-subscribe: the next poll sends one current notice frame */
            memset(&s_evt_ui, 0, sizeof s_evt_ui);
            ui_port_remote_reset();                          /* a fresh session: no stale remote finger */
        }
        break;
    default:
        break;
    }
    return 0;
}

static void adv_start(void) {
    struct ble_hs_adv_fields f = { 0 };
    f.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    const char *name = ble_svc_gap_device_name();
    f.name = (const uint8_t *)name;
    f.name_len = (unsigned int)strlen(name);
    f.name_is_complete = 1;                                        /* flags+name fit a legacy adv; the UUID rides the scan rsp */
    int rc = ble_gap_adv_set_fields(&f);
    if (rc) { ESP_LOGW(TAG, "ble: adv fields rc %d", rc); return; }
    struct ble_hs_adv_fields r = { 0 };
    r.uuids128 = (ble_uuid128_t *)&nus_svc_uuid;
    r.num_uuids128 = 1;
    r.uuids128_is_complete = 1;
    rc = ble_gap_adv_rsp_set_fields(&r);
    if (rc) { ESP_LOGW(TAG, "ble: rsp fields rc %d", rc); return; }
    struct ble_gap_adv_params ap = { 0 };
    ap.conn_mode = BLE_GAP_CONN_MODE_UND;
    ap.disc_mode = BLE_GAP_DISC_MODE_GEN;
    ap.itvl_min = ap.itvl_max = 160;                               /* 100 ms: adv-only radio events stay off the render budget */
    rc = ble_gap_adv_start(BLE_OWN_ADDR_PUBLIC, NULL, BLE_HS_FOREVER, &ap, gap_event, NULL);
    if (rc == 0) ESP_LOGI(TAG, "ble: %s adv ok", pt_companion_name());
    else ESP_LOGW(TAG, "ble: adv start rc %d", rc);
}

static void ble_on_sync(void) {
    adv_start();
}

static void host_task(void *param) {
    (void)param;
    nimble_port_run();                                             /* returns on nimble_port_stop */
    nimble_port_freertos_deinit();
}

/* ---- scene mirror (Task E1): tank_t -> packed frames ---- */

/* the fish's display name, truncated to the frame's 8 bytes on a rune boundary
 * (UTF-8 continuation bytes are 0b10xxxxxx — never end mid-rune) */
static void scene_name_copy(char *dst, const char *src) {
    int nl = (int)strlen(src);
    if (nl > SCENE_NAME_MAX) nl = SCENE_NAME_MAX;
    while (nl > 0 && (src[nl] & 0xC0) == 0x80) nl--;
    memcpy(dst, src, (size_t)nl);
    memset(dst + nl, 0, (size_t)(SCENE_NAME_MAX - nl));
}

static void scene_send_motion(tank_t *t) {
    scene_fish_motion_t mf[N_FISH_MAX];
    scene_pellet_t pl[MAX_FOOD];
    int nf = t->n_fish > N_FISH_MAX ? N_FISH_MAX : t->n_fish;
    for (int i = 0; i < nf; i++) {
        const fish_t *f = &t->fish[i];
        mf[i] = (scene_fish_motion_t){
            .x = (uint16_t)f->x, .y = (uint16_t)f->y,
            .facing = f->facing, .beat = f->beat, .pitch_b = f->pitch_b,
            .speed = f->speed, .size = f->size, .gdepth = f->gdepth,
        };
    }
    int np = 0;
    for (int i = 0; i < MAX_FOOD; i++)
        if (t->food[i].alive) {
            pl[np].x = (uint16_t)t->food[i].x;
            pl[np].y = (uint16_t)t->food[i].y;
            np++;
        }
    int len = 0;
    ble_scene_motion(s_motion_buf, (int)sizeof s_motion_buf, &len, mf, nf, pl, np);
    if (len) notify_handle(s_scene_handle, (const char *)s_motion_buf, len);
}

static void scene_send_slow(tank_t *t) {
    static scene_fish_look_t lf[N_FISH_MAX];
    int nf = t->n_fish > N_FISH_MAX ? N_FISH_MAX : t->n_fish;
    for (int i = 0; i < nf; i++) {
        const fish_t *f = &t->fish[i];
        scene_fish_look_t *l = &lf[i];
        l->color = f->color; l->fin = f->fin; l->accent = f->accent;
        l->shape = f->shape; l->fins = f->fins; l->pattern = f->pattern;
        l->body_l = f->body[0]; l->body_h = f->body[1];
        l->finl[0] = f->finl[0]; l->finl[1] = f->finl[1]; l->finl[2] = f->finl[2];
        scene_name_copy(l->name, f->name);
        l->stage = (uint8_t)f->stage;
    }
    static const uint16_t decor_items[5] = { 0, 2, 3, 4, 8 };      /* plant castle coral cluster pumpkin (tank_decor_x) */
    static const uint32_t decor_bits[5] = { SD_ITEM_PLANT, SD_ITEM_CASTLE, SD_ITEM_CORAL, SD_ITEM_CLUSTER, SD_ITEM_PUMPKIN };
    uint16_t decor_x[5];
    for (int i = 0; i < 5; i++)
        decor_x[i] = (t->sd_unlocks & decor_bits[i]) ? (uint16_t)tank_decor_x(t, decor_items[i]) : 0;
    int al = 0;
    for (int i = 0; i < ALGAE_CELLS; i++) al += t->algae[i] > 0;
    scene_slow_t s = {
        .n_fish = nf,
        .bg = t->bg_now,
        .light = t->light_manual_off ? 0 : 1,
        .trickle = t->trickle_off ? 0 : 1,
        .algae = (uint8_t)(al * 100 / ALGAE_CELLS),
        .setup_pending = progression_setup_pending() ? 1 : 0,
        .setup_page = (int8_t)setup_mirror_page(),
        .decor_x = { decor_x[0], decor_x[1], decor_x[2], decor_x[3], decor_x[4] },
        .fish = lf,
    };
    int len = 0;
    ble_scene_slow(s_slow_buf, (int)sizeof s_slow_buf, &len, &s);
    if (len) notify_handle(s_scene_handle, (const char *)s_slow_buf, len);
}

/* One parsed command line, shared by the BLE console and the Wi-Fi transport:
 * `ui <rest>` goes to the page state/action API; everything else takes the
 * director console path. Both transports drain into this on the tank task, so
 * tank_t still has a single writer. */
static void bridge_ui(tank_t *t, const char *rest);
static void dispatch_line(tank_t *t, const char *line) {
    if (!strncmp(line, "ui", 2) && (line[2] == ' ' || line[2] == '\0'))
        bridge_ui(t, line[2] == ' ' ? line + 3 : "");
    else
        director_command(t, (char *)line);   /* director mutates the line in place, same as the BLE path */
}

/* ---- Task 6: the App page state/action API over the existing NUS link ---- */

/* one `ui <rest>` line: query or action. Replies bypass the log tee so a page
 * snapshot (up to UI_RESP_CAP bytes) is not truncated to the tee's 512-byte
 * scratch. Framing: `UI|<which>|<json>` or `UI|err|<code>` (docs/ui-protocol.md). */
static void bridge_ui(tank_t *t, const char *rest) {
    char *out = s_ui_out;                               /* static scratch: see the note above */
    int page = UI_PAGE_TANK, err = UI_OK;
    int rc = ui_state_dispatch(t, rest, out, UI_RESP_CAP + 1, &page, &err);

    char *line = s_ui_line;
    int n;
    if (rc == UI_OK)
        n = snprintf(line, UI_RESP_CAP + 96, "UI|%s|%s\n", ui_page_name(page), out);
    else
        n = snprintf(line, UI_RESP_CAP + 96, "UI|err|%s\n", ui_err_token(err));
    if (n > 0) q_push(line, n);
}

/* ---- public ---- */
void ble_bridge_start(void) {
    /* Task 6: silence NimBLE's per-notify INFO. Each snapshot chunks to ~7
     * notifies; INFO on every one (4 Hz) floods the serial console, whose
     * writes are synchronous and eat the render budget. WARN keeps link
     * failures visible. */
    esp_log_level_set("NimBLE", ESP_LOG_WARN);
    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) { ESP_LOGW(TAG, "ble: nimble init failed (%d) - companion off", err); return; }
    ble_hs_cfg.sync_cb = ble_on_sync;
    /* Just Works bonding: LE Secure Connections + bonded link, no MITM/passkey
     * path (documented limitation). Ported from feature/per-device-brain-token
     * (4129887): the companion bonds before its first command, and a firmware
     * that cannot bond makes every session end in a failed pairing. */
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 0;
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_store_config_init();
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_svc_gap_device_name_set(pt_companion_name());
    int rc = ble_gatts_count_cfg(gatt_svcs);
    if (rc == 0) rc = ble_gatts_add_svcs(gatt_svcs);
    int rc_start = -1;
    if (rc == 0) rc_start = ble_gatts_start();
    ESP_LOGI(TAG, "ble: gatts count+add rc %d, start rc %d", rc, rc_start);
    if (rc) { ESP_LOGW(TAG, "ble: gatts rc %d - companion off", rc); return; }
    s_orig_vprintf = esp_log_set_vprintf(tee_vprintf);             /* replies flow to the app from here on */
    s_stat_last = esp_timer_get_time();
    s_evt_notify = false;
    memset(&s_evt_notice, 0, sizeof s_evt_notice);
    memset(&s_evt_ui, 0, sizeof s_evt_ui);
    ui_port_remote_reset();
    nimble_port_freertos_init(host_task);
    net_remote_start();   /* Task 11: the Wi-Fi TCP companion link (stubbed off in non-Wi-Fi images) */
#if CONFIG_POCKET_TANK_COMPANION_SOUND
    audio_port_set_cue_cb(ble_bridge_sound_cb);
#endif
}

void ble_bridge_poll(tank_t *t) {
    char *line = s_poll_line;                                       /* static scratch: see the note at s_ui_out */
    for (;;) {                                                     /* BLE lines -> the shared dispatch path */
        bool got;
        portENTER_CRITICAL(&s_mux); got = ble_line_pop(line, 256); portEXIT_CRITICAL(&s_mux);
        if (!got) break;
        dispatch_line(t, line);
    }
    for (;;) {                                                     /* Wi-Fi remote lines -> the same path */
        if (!net_remote_take_line(line, 256)) break;
        dispatch_line(t, line);
    }
    bool ov;
    portENTER_CRITICAL(&s_mux); ov = ble_line_overflow_take(); portEXIT_CRITICAL(&s_mux);
    if (ov) q_push("err: line too long\n", 19);

    if (s_out_dropped) { s_out_dropped = false; q_push("...(dropped lines)\n", 19); }
    for (;;) {                                                     /* replies -> notifications */
        char *reply = s_poll_reply;
        int n;
        portENTER_CRITICAL(&s_mux);
        if (!s_count) n = -1;
        else {
            int s = s_head;
            n = s_qlen[s];
            memcpy(reply, s_q[s], (size_t)n);
            s_head = (s_head + 1) % BLE_BRIDGE_SLOTS;
            s_count--;
        }
        portEXIT_CRITICAL(&s_mux);
        if (n < 0) break;
        notify_handle(s_out_handle, reply, n);
    }

    /* scene mirror (Task E1): motion 'M' ~10 Hz, slow snapshot 'S' 1 Hz, both
     * snapshot-style so a lost notify self-heals on the next one. Yields to the
     * active Wi-Fi transport: while a TCP READY link owns the tank snapshot the
     * BLE scene mirror stays silent (no dual-source state); STAT/EVT/LINE and
     * the link heartbeat keep running. */
    if (s_scene_notify && !net_remote_active()) {
        int64_t now = esp_timer_get_time();
        if (now - s_scene_motion_last >= 100000) {
            s_scene_motion_last = now;
            scene_send_motion(t);
        }
        if (now - s_scene_slow_last >= 1000000) {
            s_scene_slow_last = now;
            scene_send_slow(t);
        }
    }

    /* TANK (Task 3): real tank-state PTK1 frames at 15 Hz, drained from the
     * one-slot handoff main.c fills under the tank loop; never the live tank_t.
     * Yields to the active Wi-Fi transport: it drains its own 6 Hz mailbox. */
    if (!net_remote_active())
        ble_tank_poll((uint32_t)(esp_timer_get_time() / 1000), s_conn, s_tank_handle, s_tank_notify);

    s_frames++;                                                    /* 1 Hz stat */
    int64_t now = esp_timer_get_time();
    /* Fire on a BLE subscription, or whenever the TCP companion is READY: the
     * Wi-Fi link carries STAT over its own LINE stream and must not depend on a
     * BLE subscriber being present. */
    if ((s_stat_notify || net_remote_active()) && now - s_stat_last >= 1000000) {
        int f = t->n_fish;
        float hu = 0;
        for (int i = 0; i < f; i++) hu += t->fish[i].hunger;
        if (f) hu /= f;
        int pe = 0;
        for (int i = 0; i < MAX_FOOD; i++) pe += t->food[i].alive != 0;
        int al = 0;
        for (int i = 0; i < ALGAE_CELLS; i++) al += t->algae[i] > 0;
        float fps = s_frames * 1000000.0f / (float)(now - s_stat_last);
        ble_stat_json(s_last_stat, (int)sizeof s_last_stat, f, hu, pe, (int)t->ravenous,
                      t->night ? 1 : 0, al, (int)t->sd_balance, t->trickle_off ? 0 : 1,
                      fps, brightness_level(), audio_port_volume());
        s_frames = 0;
        s_stat_last = now;
        if (net_remote_active()) remote_stat_reply(s_last_stat);
        else notify_handle(s_stat_handle, s_last_stat, (int)strlen(s_last_stat));
    }

    /* EVT (Task 2): notice snapshots - the step machine emits an up frame on
       change, a 1 s heartbeat while up, and one gone frame; the rest is quiet.
       EVT 与 STAT 同口径：BLE 订阅者或 Wi-Fi READY 二者其一（EVT 是 App 画
       setup 页 / 公告的唯一来源，纯 Wi-Fi 连接时不能等 BLE 订阅位）。 */
    if (ble_event_stream_on(s_evt_notify, net_remote_active())) {
        char line[96];
        const int len = ble_event_notice_step(&s_evt_notice, notice_current(),
                                              esp_timer_get_time(), line, (int)sizeof line);
        if (len > 0) {
            if (net_remote_active()) remote_evt_reply(line, len);
            else notify_handle(s_evt_handle, line, len);
        }
    }

    /* EVT (Task F1 commit 2): ui snapshot - one frame on any change, a 1 s
       heartbeat while unchanged; the rest is quiet. 门控同 STAT：BLE 订阅者或
       Wi-Fi READY 二者其一。 */
    if (ble_event_stream_on(s_evt_notify, net_remote_active())) {
        static char s_ui_evt_line[BLE_UI_EVENT_CAP];
        const char *modal = render_give_modal_step(t) != RENDER_GM_OFF ? "give" : "";
        setup_view_t sv; setup_view_get(&sv);
        octo_mirror_t mirror;
        octopus_mirror_get(&mirror);
        int octo[OCTO_MIRROR_N];
        octopus_mirror_to_ints(&mirror, octo);
        int breed[BREED_MIRROR_N];
        render_breed_mirror_get(t, breed, BREED_MIRROR_N);
        const int len = ble_event_ui_step(&s_evt_ui, touch_port_selected(), t->tool, modal,
                        touch_port_battery(), touch_port_touch_lock(), t->night, &sv,
                        esp_timer_get_time(), s_ui_evt_line, (int)sizeof s_ui_evt_line,
                        octo, OCTO_MIRROR_N, breed, BREED_MIRROR_N);
        if (len > 0) {
            if (net_remote_active()) remote_evt_reply(s_ui_evt_line, len);
            else notify_handle(s_evt_handle, s_ui_evt_line, len);
        }
    }

    /* Wi-Fi transport's own snapshot mailbox (6 Hz, own clock); the tank task
     * never touches the socket. */
    net_remote_poll(t);
}

void ble_bridge_event_sd(int n) {
    if (n <= 0) return;
    if (!net_remote_active() && (!s_evt_notify || s_conn == BLE_HS_CONN_HANDLE_NONE)) return;
    char line[48];
    const int len = ble_event_sd(line, (int)sizeof line, n);
    if (len > 0) {
        if (net_remote_active()) remote_evt_reply(line, len);
        else notify_handle(s_evt_handle, line, len);
    }
}

static void ble_bridge_sound_cb(int cue, int pitch_q8, bool start) {
    ble_bridge_event_sound(cue, pitch_q8, start);
}

void ble_bridge_event_sound(int cue, int pitch_q8, bool start) {
    if (!net_remote_active() && (!s_evt_notify || s_conn == BLE_HS_CONN_HANDLE_NONE)) return;
    if (cue < 0 || cue >= SND_COUNT) return;
    if (SND_CUES[cue].n_var == 0) return;              /* deferred: 板端本来就静音 */
    char line[96];
    const int len = ble_event_sound(line, (int)sizeof line, SND_CUES[cue].name,
                                    pitch_q8, (int)SND_CUES[cue].gain_q8, !start);
    if (len > 0) {
        if (net_remote_active()) remote_evt_reply(line, len);
        else notify_handle(s_evt_handle, line, len);
    }
}
