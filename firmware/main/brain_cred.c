/* brain_cred.c - see brain_cred.h. NVS namespace "brain": keys "token" and
 * "name". No partition-layout change; only these two keys are touched. */
#include "brain_cred.h"

#include "nvs.h"
#include "esp_mac.h"
#include <string.h>

#define BRAIN_NS   "brain"
#define KEY_TOKEN  "token"
#define KEY_NAME   "name"

static bool open_rd(nvs_handle_t *h) {
    return nvs_open(BRAIN_NS, NVS_READONLY, h) == ESP_OK;
}

static bool open_rw(nvs_handle_t *h) {
    return nvs_open(BRAIN_NS, NVS_READWRITE, h) == ESP_OK;
}

bool brain_cred_get(char out[BRAIN_TOKEN_LEN + 1]) {
    if (!out) return false;
    nvs_handle_t h;
    if (!open_rd(&h)) return false;
    char tmp[BRAIN_TOKEN_LEN + 1];
    size_t n = sizeof tmp;
    esp_err_t e = nvs_get_str(h, KEY_TOKEN, tmp, &n);
    nvs_close(h);
    if (e != ESP_OK) return false;
    if (!brain_token_valid(tmp)) return false;      /* corrupt / wrong length: no token */
    memcpy(out, tmp, sizeof tmp);
    return true;
}

bool brain_cred_set(const char *token) {
    if (!token) return false;
    char normalized[BRAIN_TOKEN_LEN + 1];
    if (!brain_token_normalize(token, normalized)) return false;   /* invalid: never persisted */
    nvs_handle_t h;
    if (!open_rw(&h)) return false;
    esp_err_t e = nvs_set_str(h, KEY_TOKEN, normalized);
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
    memset(normalized, 0, sizeof normalized);
    return e == ESP_OK;
}

bool brain_cred_set_name(const char *name) {
    nvs_handle_t h;
    if (!open_rw(&h)) return false;
    esp_err_t e;
    if (!name || name[0] == '\0') {
        e = nvs_erase_key(h, KEY_NAME);           /* empty: clear, never store "" */
        if (e == ESP_OK || e == ESP_ERR_NVS_NOT_FOUND) e = nvs_commit(h);
    } else {
        if (!brain_name_valid(name)) { nvs_close(h); return false; }
        e = nvs_set_str(h, KEY_NAME, name);
        if (e == ESP_OK) e = nvs_commit(h);
    }
    nvs_close(h);
    return e == ESP_OK;
}

bool brain_cred_name(char out[BRAIN_NAME_LEN + 1]) {
    if (!out) return false;
    nvs_handle_t h;
    if (!open_rd(&h)) return false;
    char tmp[BRAIN_NAME_LEN + 1];
    size_t n = sizeof tmp;
    esp_err_t e = nvs_get_str(h, KEY_NAME, tmp, &n);
    nvs_close(h);
    if (e != ESP_OK) return false;
    if (n == 0 || tmp[0] == '\0') return false;
    if (!brain_name_valid(tmp)) return false;
    memcpy(out, tmp, sizeof tmp);
    return true;
}

bool brain_cred_clear(void) {
    nvs_handle_t h;
    if (!open_rw(&h)) return false;
    esp_err_t e1 = nvs_erase_key(h, KEY_TOKEN);
    esp_err_t e2 = nvs_erase_key(h, KEY_NAME);
    bool ok = (e1 == ESP_OK || e1 == ESP_ERR_NVS_NOT_FOUND) &&
              (e2 == ESP_OK || e2 == ESP_ERR_NVS_NOT_FOUND);
    if (ok) ok = nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

bool brain_cred_has(void) {
    char token[BRAIN_TOKEN_LEN + 1];
    return brain_cred_get(token);
}

void brain_cred_device_id(char out[13]) {
    if (!out) return;
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(out, 13, "%02x%02x%02x%02x%02x%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}
