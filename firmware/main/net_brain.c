/* net_brain.c — the cloud fish brain on the device (CONFIG_POCKET_TANK_WIFI only).
 *
 * Shape line-for-line aligned with advisor_llm_esp.c: a pending[N_FISH_SLOTS]
 * set, one in-flight request slot, a round-robin g_next, a hungry-first
 * pick_next, roster_shift invalidation, and the return semantic out = f->goal
 * until the response arrives for this fish. The one difference: the worker
 * does not run the local model — it POSTs the encoded state line to the cloud
 * /decide endpoint and parses the 4-field reply JSON.
 *
 * Privacy: the per-device token goes into the X-Device-Token header only,
 * inside the worker; it is read fresh from NVS for every request and is never
 * written to a log, a reply line, or an error message. The state line is not
 * a secret; the token is not the state.
 */
#include "net_brain.h"
#include "update.h"
#include "advisor_core.h"
#include "brain_cred.h"
#include "brain_reply.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_http_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define BRAIN_STACK   8192
#define BRAIN_PRIO    4
#define BRAIN_CORE    1
#define BRAIN_TIMEOUT_MS 6000
#define BRAIN_BODY_CAP   256
#define READY_CACHE_US   1000000   /* 1 s: net_port_ip is not queried every frame */
#define BAD_REPLY_GAP_US (60LL * 1000000)   /* throttled warning: one line per 60 s */

static const char *TAG = "net_brain";

static TaskHandle_t g_task;
static SemaphoreHandle_t g_mx, g_req_sem;
static char g_req_state[400]; static int g_req_fish = -1;
static goal_t g_resp_goal; static int g_resp_fish = -1; static bool g_busy;
static bool g_pending[N_FISH_SLOTS]; static int g_next;
/* the roster a request was made against (tank_t.roster_shift): a fish sold
 * shifts the slots, and a decision asked for the old ones is dropped */
static uint8_t g_gen, g_req_gen, g_resp_gen;
static int64_t g_ready_at_us; static bool g_ready_cache;
static int64_t g_bad_last_us;
/* outcome counters for the status line / `brain status`; all read and written
 * under g_mx (no second lock). g_http 0 = never requested, -1 = transport
 * failure; g_last_us -1 when no request has ended yet. */
static unsigned g_ok, g_fail;
static int g_http = 0, g_goal = -1, g_ms = -1;
static int64_t g_last_us = -1;

/* reply body collected by the HTTP event handler. Only one request is in
 * flight at a time, so the worker-local context is safe to pass as
 * user_data. The http client reads and delivers the body in ON_DATA chunks
 * during perform(); reading again afterwards returns 0 (complete), so the
 * buffer is filled here and parsed once after perform. */
struct brain_body { char *buf; size_t cap; size_t len; };

static esp_err_t brain_http_event(esp_http_client_event_t *evt) {
    if (evt->event_id == HTTP_EVENT_ON_DATA && evt->user_data) {
        struct brain_body *b = evt->user_data;
        size_t space = b->cap > 0 ? b->cap - 1 - b->len : 0;
        size_t n = evt->data_len < (int)space ? (size_t)evt->data_len : space;
        if (n > 0) {
            memcpy(b->buf + b->len, evt->data, n);
            b->len += n;
            b->buf[b->len] = '\0';
        }
    }
    return ESP_OK;
}

static void bad_reply_throttled(const char *why, const char *body) {
    int64_t now = esp_timer_get_time();
    if (now - g_bad_last_us < BAD_REPLY_GAP_US) return;
    g_bad_last_us = now;
    /* the reply body carries no state or token; the first 96 bytes keep the
     * refusal diagnosable without dumping the whole reply. */
    ESP_LOGW(TAG, "cloud brain reply %s; body %.96s; keeping the last goal",
             why, body ? body : "");
}

static void worker(void *arg) {
    (void)arg;
    for (;;) {
        xSemaphoreTake(g_req_sem, portMAX_DELAY);
        xSemaphoreTake(g_mx, portMAX_DELAY);
        int fish = g_req_fish; uint8_t gen = g_req_gen; char st[400]; strcpy(st, g_req_state);
        g_req_fish = -1; g_busy = true;
        xSemaphoreGive(g_mx);

        int64_t t0 = esp_timer_get_time();
        goal_t g = { .id = GOAL_COUNT, .urgency = 0, .confidence = 1.0f, .runner_up = GOAL_COUNT };
        bool ok = false;
        char body[BRAIN_BODY_CAP]; body[0] = 0;
        struct brain_body body_ctx = { .buf = body, .cap = sizeof body, .len = 0 };
        char token[BRAIN_TOKEN_LEN + 1] = {0};
        char device_id[13] = {0};
        char device_name[BRAIN_NAME_LEN + 1] = {0};
        bool have_token = brain_cred_get(token);   /* fresh from NVS for this request */

        esp_http_client_config_t cfg = {
            .url = CONFIG_POCKET_TANK_BRAIN_URL,
            .method = HTTP_METHOD_POST,
            .timeout_ms = BRAIN_TIMEOUT_MS,
            .disable_auto_redirect = false,
            .event_handler = brain_http_event,
            .user_data = &body_ctx,
        };
        esp_http_client_handle_t c = esp_http_client_init(&cfg);
        int status = 0;   /* 0: perform failed; a non-zero value is the HTTP code */
        if (c && have_token) {
            brain_cred_device_id(device_id);
            esp_http_client_set_header(c, "Content-Type", "text/plain");
            esp_http_client_set_header(c, "X-Device-Id", device_id);
            esp_http_client_set_header(c, "X-Device-Token", token);   /* header only; never logged */
            if (brain_cred_name(device_name) && device_name[0])
                esp_http_client_set_header(c, "X-Device-Name", device_name);
            esp_http_client_set_post_field(c, st, strlen(st));
            esp_err_t e = esp_http_client_perform(c);
            status = e == ESP_OK ? esp_http_client_get_status_code(c) : 0;
            /* body filled by brain_http_event's ON_DATA chunks; perform leaves
             * the stream complete, so no post-perform read loop is needed. */
            esp_http_client_cleanup(c);

            /* non-200: throttled 60 s, no body / token / request line in the log. */
            if (status != 200)
                bad_reply_throttled(status == 401 ? "unauthorized: token rejected" : "http reply not 200", "");

            if (status == 200) {
                const char *reason = NULL;
                goal_t parsed = { .id = GOAL_COUNT, .urgency = 0, .confidence = 1.0f, .runner_up = GOAL_COUNT };
                if (brain_reply_parse(body, &parsed, &reason)) {
                    g = parsed;
                    ok = true;
                } else {
                    bad_reply_throttled(reason ? reason : "reply refused", body);
                }
            }
        } else if (c) {
            esp_http_client_cleanup(c);
            bad_reply_throttled("no device token", "");   /* no stored token: no request, keep the last goal */
        }
        memset(token, 0, sizeof token);
        memset(device_id, 0, sizeof device_id);
        memset(device_name, 0, sizeof device_name);

        int64_t dt = esp_timer_get_time() - t0;
        if (ok) {
            ESP_LOGI(TAG, "%s -> %s urgency %.0f p=%.2f [%lu ms]", st,
                     g.id < GOAL_COUNT ? GOAL_NAMES[g.id] : "?", g.urgency, g.confidence,
                     (unsigned long)(dt / 1000));
        }
        xSemaphoreTake(g_mx, portMAX_DELAY);
        if (ok) { g_resp_goal = g; g_resp_fish = fish; g_resp_gen = gen; }
        g_busy = false;
        if (!have_token) {
            g_fail++;   /* no request issued: http/goal/ms/age keep the last values */
        } else {
            if (ok) { g_ok++; g_goal = (int)g.id; } else { g_fail++; }
            g_http = status ? status : -1;
            g_ms = (int)(dt / 1000);
            g_last_us = t0 + dt;
        }
        xSemaphoreGive(g_mx);
    }
}

bool net_brain_init(void) {
    g_mx = xSemaphoreCreateMutex();
    g_req_sem = xSemaphoreCreateBinary();
    /* the HTTP worker on core 1; render/tank own core 0. No model, no PSRAM:
       only the task and the signalling semaphores. */
    if (!g_mx || !g_req_sem ||
        xTaskCreatePinnedToCore(worker, "net_brain", BRAIN_STACK, NULL, BRAIN_PRIO, &g_task, BRAIN_CORE) != pdPASS) {
        ESP_LOGE(TAG, "cloud brain worker start failed");
        if (g_task) { vTaskDelete(g_task); g_task = NULL; }
        if (g_mx) { vSemaphoreDelete(g_mx); g_mx = NULL; }
        if (g_req_sem) { vSemaphoreDelete(g_req_sem); g_req_sem = NULL; }
        return false;
    }
    ESP_LOGI(TAG, "cloud brain worker up (core %d)", BRAIN_CORE);
    return true;
}

bool net_brain_ready(void) {
    if (g_task == NULL) return false;
    int64_t now = esp_timer_get_time();
    if (now - g_ready_at_us < READY_CACHE_US) return g_ready_cache;
    char ip[32];
    bool have_ip = net_port_ip(ip, sizeof ip);
    g_ready_cache = have_ip && brain_cred_has();   /* no token: fall back before any request */
    g_ready_at_us = now;
    return g_ready_cache;
}

void net_brain_stats(net_brain_stats_t *out) {
    if (!out) return;
    out->ok = 0; out->fail = 0; out->http = 0; out->goal = -1; out->ms = -1; out->age_s = -1;
    if (g_mx == NULL) return;   /* worker never started: the all-zero / -1 defaults stand */
    xSemaphoreTake(g_mx, portMAX_DELAY);
    out->ok = g_ok; out->fail = g_fail; out->http = g_http;
    out->goal = g_goal; out->ms = g_ms;
    out->age_s = g_last_us < 0 ? -1 : (int)((esp_timer_get_time() - g_last_us) / 1000000);
    xSemaphoreGive(g_mx);
}

void net_brain_boot_join(void) {
    char ssid[NET_SSID_MAX + 1], pass[NET_PASS_MAX + 1];
    if (!net_port_creds_get(ssid, pass)) return;   /* no saved creds: no-op, never block */
    net_port_connect_start(ssid, pass);
    ESP_LOGI(TAG, "boot join saved network '%s'", ssid);   /* SSID only; the password is never logged */
}

static int pick_next(const tank_t *t) {
    for (int k = 0; k < N_FISH_SLOTS; k++) {               /* (every swimmer: visitors too; a fish next door is not asked) */
        int i = (g_next + k) % N_FISH_SLOTS;
        if (g_pending[i] && !tank_swims(t, i)) g_pending[i] = false;
        if (!g_pending[i]) continue;
        const fish_t *f = &t->fish[i];
        if (f->hunger > 8.0f && f->goal.id != GOAL_SEEK_FOOD) return i;
    }
    for (int k = 0; k < N_FISH_SLOTS; k++) {
        int i = (g_next + k) % N_FISH_SLOTS;
        if (g_pending[i]) return i;
    }
    return -1;
}

goal_t net_brain_advisor(const tank_t *t, int fish_idx, bool request) {
    const fish_t *f = &t->fish[fish_idx];
    goal_t out = f->goal;
    if (g_task == NULL) return out;
    xSemaphoreTake(g_mx, portMAX_DELAY);
    if (t->roster_shift != g_gen) { g_gen = t->roster_shift;   /* (slots shifted - an arrival shifts none: its decisions stand) */
        memset(g_pending, 0, sizeof g_pending); if (g_resp_gen != g_gen) g_resp_fish = -1; }
    if (g_resp_fish == fish_idx && g_resp_gen != g_gen) g_resp_fish = -1;   /* asked of the slot's last tenant */
    if (g_resp_fish == fish_idx) {
        if (g_resp_goal.id < GOAL_COUNT) out = g_resp_goal;
        g_resp_fish = -1;
    }
    if (request) g_pending[fish_idx] = true;
    if (!g_busy && g_req_fish < 0 && g_pending[fish_idx] && pick_next(t) == fish_idx) {
        g_pending[fish_idx] = false;
        g_next = (fish_idx + 1) % N_FISH_SLOTS;
        advisor_core_encode(t, fish_idx, g_req_state, sizeof g_req_state);
        g_req_fish = fish_idx; g_req_gen = g_gen;
        xSemaphoreGive(g_req_sem);
    }
    xSemaphoreGive(g_mx);
    return out;
}
