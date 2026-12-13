/* net_llm_esp.c — device seam for net_llm.c (CONFIG_POCKET_TANK_WIFI build only).
 *
 * Binds the platform-independent chat turn to the S3's own radio: the port
 * helpers (radio/IP/heap/join), an NVS store for url/model/key, and the blocking
 * HTTP exchange on a dedicated worker (8 KB stack, priority 4, core 1) so the
 * tank/director task never waits on the network.
 *
 * Privacy: the API key lives in NVS under the "llm" namespace. It is copied
 * into the Authorization header only inside the worker; it is never written to
 * a log, a reply line, or an error message. The `show` line reports key=yes/no.
 */
#include "net_llm.h"
#include "update.h"

#include "esp_log.h"
#include "esp_http_client.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define LLM_NVS_NS   "llm"
#define LLM_STACK    8192
#define LLM_PRIO     4
#define LLM_CORE     1
#define KEY_CAP      128

static const char *TAG = "net_llm";

/* ---- NVS store (url/model plain; key secret, never logged) ---- */
static bool ns_get(const char *key, char *out, size_t cap) {
    nvs_handle_t h;
    if (nvs_open(LLM_NVS_NS, NVS_READONLY, &h) != ESP_OK) { out[0] = 0; return false; }
    size_t n = cap;
    esp_err_t e = nvs_get_str(h, key, out, &n);
    nvs_close(h);
    if (e != ESP_OK) { out[0] = 0; return false; }
    out[cap - 1] = 0;
    return true;
}

static bool ns_set(const char *key, const char *val) {
    nvs_handle_t h;
    if (nvs_open(LLM_NVS_NS, NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t e;
    if (val && val[0]) e = nvs_set_str(h, key, val);
    else e = nvs_erase_key(h, key);
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
    return e == ESP_OK;
}

/* ---- the worker: one in-flight HTTP POST off the director task ---- */
static TaskHandle_t s_task;
static volatile bool s_done;
static volatile int s_status;
static char s_resp[NET_LLM_BODY_CAP];
static char s_req_url[NET_URL_MAX + 1];
static char s_req_body[1024];

static void llm_worker(void *arg) {
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(portMAX_DELAY, pdTRUE);
        int status = 0;
        char resp[NET_LLM_BODY_CAP];
        resp[0] = 0;

        esp_http_client_config_t cfg = {
            .url = s_req_url,
            .method = HTTP_METHOD_POST,
            .timeout_ms = NET_LLM_TIMEOUT_MS,
            .disable_auto_redirect = false,
        };
        esp_http_client_handle_t c = esp_http_client_init(&cfg);
        if (!c) { s_status = 0; s_done = true; continue; }

        esp_http_client_set_header(c, "Content-Type", "application/json");
        char key[KEY_CAP] = "";
        if (ns_get("key", key, sizeof key) && key[0]) {
            char auth[KEY_CAP + 16];
            snprintf(auth, sizeof auth, "Bearer %s", key);   /* header only; never logged */
            esp_http_client_set_header(c, "Authorization", auth);
        }
        esp_http_client_set_post_field(c, s_req_body, strlen(s_req_body));

        esp_err_t e = esp_http_client_perform(c);
        if (e == ESP_OK) status = esp_http_client_get_status_code(c);
        else status = 0;                                  /* transport/timeout -> timeout */
        int r = esp_http_client_read(c, resp, sizeof resp - 1);
        if (r > 0) resp[r] = 0; else resp[0] = 0;
        esp_http_client_cleanup(c);

        s_status = status;
        snprintf(s_resp, sizeof s_resp, "%s", resp);
        s_done = true;
    }
}

/* ---- seam callbacks ---- */
static bool esp_has_radio(void) { return net_port_has_radio(); }
static bool esp_ip(char *out, size_t cap) { return net_port_ip(out, cap); }
static int  esp_internal(void) { return net_port_internal_free(); }
static int  esp_state(void) { return net_port_connect_state(); }

static bool esp_join(void) {
    char ssid[NET_SSID_MAX + 1], pass[NET_PASS_MAX + 1];
    if (!net_port_creds_get(ssid, pass)) return false;
    net_port_connect_start(ssid, pass);
    return true;
}

static void esp_begin(const char *url, const char *body) {
    snprintf(s_req_url, sizeof s_req_url, "%s", url);
    snprintf(s_req_body, sizeof s_req_body, "%s", body);
    s_done = false;
    if (!s_task) {
        if (xTaskCreatePinnedToCore(llm_worker, "llm", LLM_STACK, NULL, LLM_PRIO, &s_task, LLM_CORE) != pdPASS) {
            ESP_LOGW(TAG, "llm worker start failed");
            s_done = true;
            return;
        }
    }
    xTaskNotify(s_task, 0, eSetValueWithOverwrite);
}

static bool esp_result(int *status, char *resp, size_t cap) {
    if (!s_done) return false;
    *status = s_status;
    snprintf(resp, cap, "%s", s_resp);
    return true;
}

static bool esp_store_get(const char *key, char *out, size_t cap) { return ns_get(key, out, cap); }
static bool esp_store_set(const char *key, const char *val) { return ns_set(key, val); }

static const net_llm_seam_t esp_seam = {
    esp_has_radio, esp_ip, esp_internal, esp_state, esp_join,
    esp_begin, esp_result, esp_store_get, esp_store_set
};

const net_llm_seam_t *net_llm_esp_seam(void) { return &esp_seam; }
