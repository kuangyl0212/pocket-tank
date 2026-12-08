/* ble_bridge.c — the companion app's GATT console bridge (Task A5).
 *
 * Services (pinned by the plan):
 *   NUS  6E400001-B5A3-F393-E0A9-E50E24DCCA9E
 *     cmd 6E400002-...  WRITE | WRITE_NO_RSP   -> ble_line (tank task drains)
 *     out 6E400003-...  NOTIFY                 <- reply lines (the log tee)
 *   STAT 6E400005-B5A3-F393-E0A9-E50E24DCCA9E
 *     stat 6E400006-... READ | NOTIFY, 1 Hz    <- {"f":..,"hu":..,...}
 *
 * Threading: NimBLE host task runs the GATT callbacks; the tank task runs
 * ble_bridge_poll. The two meet only in ble_line (guarded) and the reply
 * queue (guarded). Replies are captured with an esp_log_set_vprintf tee:
 * lines tagged "director" or "pocket-tank" are forwarded to the queue and
 * everything still goes to the real vprintf, so the serial console and the
 * boot log are untouched.
 */
#include "ble_bridge.h"

#include "ble_line.h"
#include "ble_stat.h"
#include "director.h"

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
#define BLE_BRIDGE_CAP 320      /* one reply line (the show_state rows run ~250 chars) */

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

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static bool s_out_notify, s_stat_notify;
static uint16_t s_out_handle, s_stat_handle;
static char s_last_stat[192];
static int s_frames;
static int64_t s_stat_last;
static bool s_out_dropped;   /* the reply queue overflowed since the last poll */

/* ---- the reply queue (tee pushes from any task; poll drains on the tank task) ---- */
static char s_q[BLE_BRIDGE_SLOTS][BLE_BRIDGE_CAP];
static int s_qlen[BLE_BRIDGE_SLOTS];
static int s_head, s_count;

static void q_push(const char *line, int n) {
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
        if (!om) return;
        ble_gatts_notify_custom(s_conn, handle, om);
    }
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
    { 0 },
};

/* ---- GAP ---- */
static void adv_start(void);

static int gap_event(struct ble_gap_event *event, void *arg) {
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        s_conn = event->connect.conn_handle;
        portENTER_CRITICAL(&s_mux); ble_line_reset(); portEXIT_CRITICAL(&s_mux);   /* no half lines across connects */
        ESP_LOGI(TAG, "ble: connected (%d)", s_conn);
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "ble: disconnected (reason %d)", event->disconnect.reason);
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        s_out_notify = s_stat_notify = false;
        portENTER_CRITICAL(&s_mux); ble_line_reset(); portEXIT_CRITICAL(&s_mux);
        adv_start();                                               /* keep serving */
        break;
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == s_out_handle) s_out_notify = event->subscribe.cur_notify != 0;
        if (event->subscribe.attr_handle == s_stat_handle) s_stat_notify = event->subscribe.cur_notify != 0;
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
    if (rc == 0) ESP_LOGI(TAG, "ble: PocketReef adv ok");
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

/* ---- public ---- */
void ble_bridge_start(void) {
    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) { ESP_LOGW(TAG, "ble: nimble init failed (%d) - companion off", err); return; }
    ble_hs_cfg.sync_cb = ble_on_sync;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_svc_gap_device_name_set("PocketReef");
    int rc = ble_gatts_count_cfg(gatt_svcs);
    if (rc == 0) rc = ble_gatts_add_svcs(gatt_svcs);
    int rc_start = -1;
    if (rc == 0) rc_start = ble_gatts_start();
    ESP_LOGI(TAG, "ble: gatts count+add rc %d, start rc %d", rc, rc_start);
    if (rc) { ESP_LOGW(TAG, "ble: gatts rc %d - companion off", rc); return; }
    s_orig_vprintf = esp_log_set_vprintf(tee_vprintf);             /* replies flow to the app from here on */
    s_stat_last = esp_timer_get_time();
    nimble_port_freertos_init(host_task);
}

void ble_bridge_poll(tank_t *t) {
    char line[256];
    for (;;) {                                                     /* BLE lines -> the same path serial takes */
        bool got;
        portENTER_CRITICAL(&s_mux); got = ble_line_pop(line, sizeof line); portEXIT_CRITICAL(&s_mux);
        if (!got) break;
        director_command(t, line);
    }
    bool ov;
    portENTER_CRITICAL(&s_mux); ov = ble_line_overflow_take(); portEXIT_CRITICAL(&s_mux);
    if (ov) q_push("err: line too long\n", 19);

    if (s_out_dropped) { s_out_dropped = false; q_push("...(dropped lines)\n", 19); }
    for (;;) {                                                     /* replies -> notifications */
        char reply[BLE_BRIDGE_CAP];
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

    s_frames++;                                                    /* 1 Hz stat */
    int64_t now = esp_timer_get_time();
    if (s_stat_notify && now - s_stat_last >= 1000000) {
        int f = t->n_fish;
        float hu = 0;
        for (int i = 0; i < f; i++) hu += t->fish[i].hunger;
        if (f) hu /= f;
        int pe = 0;
        for (int i = 0; i < MAX_FOOD; i++) pe += t->food[i].alive != 0;
        int al = 0;
        for (int i = 0; i < ALGAE_CELLS; i++) al += t->algae[i] > 0;
        float fps = s_frames * 1000000.0f / (float)(now - s_stat_last);
        ble_stat_json(s_last_stat, (int)sizeof s_last_stat, f, hu, pe, (int)t->ravenous, t->night ? 1 : 0,
                      al, (int)t->sd_balance, t->trickle_off ? 0 : 1, fps);
        s_frames = 0;
        s_stat_last = now;
        notify_handle(s_stat_handle, s_last_stat, (int)strlen(s_last_stat));
    }
}
