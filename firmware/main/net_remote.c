/* net_remote.c — Wi-Fi TCP transport for the companion link (Task 11, design §5.4).
 *
 * One client on the station IP, port CONFIG_POCKET_TANK_REMOTE_PORT. Framing:
 *   u8 type | u16 little-endian length | payload
 *   LINE 1 (bidirectional text, no '\n'), SNAPSHOT 2, HELLO 3, AUTH 4,
 *   PING 5, PONG 6.
 *
 * Threading contract (see net_remote.h):
 *   - the `remote` task owns the socket, parses frames and feeds the command
 *     ring; it never touches tank_t;
 *   - the tank task drains the command ring, posts snapshot frames to the
 *     one-slot mailbox and pushes reply lines to the TX ring;
 *   - the socket is closed only by the remote task; net_remote_disconnect()
 *     just sets a flag.
 *
 * RAM gates: start refused below START_MIN_FREE internal bytes; a connected
 * client is dropped below RUN_MIN_FREE. TX text ring and the snapshot mailbox
 * live in PSRAM, falling back to internal RAM; a buffer failure keeps the
 * transport off rather than starving the tank.
 */
#include "net_remote.h"

#include <string.h>
#include <stdlib.h>
#include <errno.h>

#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_heap_caps.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

#include "ble_tank_frame.h"
#include "remote_ring.h"

#ifndef CONFIG_POCKET_TANK_REMOTE_PORT
#define CONFIG_POCKET_TANK_REMOTE_PORT 8266
#endif

/* ---- wire types (design §5.4) ---- */
#define RT_LINE     1
#define RT_SNAPSHOT 2
#define RT_HELLO    3
#define RT_AUTH     4
#define RT_PING     5
#define RT_PONG     6

/* ---- tuning (plan Step 4) ---- */
#define REMOTE_TANK_PERIOD_MS 167u   /* 6 Hz snapshot throttle, own clock: BLE keeps 250 ms */
#define AUTH_TIMEOUT_MS       2000
#define PING_TIMEOUT_MS       15000
#define SELECT_SNAP_MS        20     /* a pending snapshot: drain it fast, not 200 ms */
#define SELECT_IDLE_MS        200
#define START_MIN_FREE        7500  /* internal bytes needed to start the listener */
#define RUN_MIN_FREE          4096   /* below this a connected client is dropped */
#define RETRY_GATE_MS         30000
#define REMOTE_STACK          3072
#define REMOTE_PRIO           4
#define REMOTE_CORE           1

#define TX_SLOTS 2
#define TX_CAP   2176                 /* one UI response (<= UI_RESP_CAP 2048) fits a slot */
#define SNAP_CAP 8192

static const char *TAG = "net_remote";

/* net_port seam (net_port_esp.c / net_port_stub.c): no shared header today. */
extern bool net_port_ip(char *out, size_t cap);
extern int  net_port_internal_free(void);

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static remote_lines_t s_lines;

static char  *s_tx[TX_SLOTS];
static int    s_tx_len[TX_SLOTS];
static int    s_tx_head, s_tx_count;

static uint8_t *s_snap;
static size_t   s_snap_len;
static bool     s_snap_pending;

static ble_tank_frame_t s_frame;

static int  s_client = -1;
static int  s_listen = -1;
enum { ST_LISTEN, ST_HELLO, ST_WAIT_AUTH, ST_READY };
static int  s_state = ST_LISTEN;
static bool s_active;
static bool s_close_req;
static bool s_started;
static bool s_failed;
static TaskHandle_t s_task;
static int64_t s_state_us;
static int64_t s_last_ping_us;
static int64_t s_last_gate_ms;
static char  s_token[33];
static bool  s_token_loaded;

/* RX accumulation (remote task only, guarded by s_mux) */
static uint8_t s_rx[SNAP_CAP + 16];
static size_t  s_rx_len;
static uint8_t s_rx_tmp[2048];   /* recv scratch: the remote task is a single instance */

/* ---- token (NVS "tank" / "rtoken"; never logged except the `link token` reply) ---- */
static void token_regenerate(void) {
    uint8_t raw[16];
    esp_fill_random(raw, sizeof raw);
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 16; i++) {
        s_token[2 * i]     = hex[raw[i] >> 4];
        s_token[2 * i + 1] = hex[raw[i] & 15];
    }
    s_token[32] = '\0';
    nvs_handle_t h;
    if (nvs_open("tank", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, "rtoken", s_token);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void token_load(void) {
    if (s_token_loaded) return;
    s_token[0] = '\0';
    nvs_handle_t h;
    if (nvs_open("tank", NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof s_token;
        if (nvs_get_str(h, "rtoken", s_token, &n) != ESP_OK) s_token[0] = '\0';
        nvs_close(h);
    }
    if (!s_token[0]) token_regenerate();
    s_token_loaded = true;
}

const char *net_remote_token(void) { token_load(); return s_token; }

void net_remote_token_reset(void) { token_regenerate(); net_remote_disconnect(); }

/* ---- public: tank task side ---- */

bool net_remote_active(void) { return s_active; }

void net_remote_reply(const char *s, int n) {
    if (!s || n <= 0) return;
    int len = n;
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r')) len--;
    if (len <= 0) return;
    portENTER_CRITICAL(&s_mux);
    if (s_tx_count == TX_SLOTS) {                 /* drop oldest */
        s_tx_head = (s_tx_head + 1) % TX_SLOTS;
        s_tx_count--;
    }
    int slot = (s_tx_head + s_tx_count) % TX_SLOTS;
    int copy = len < TX_CAP - 1 ? len : TX_CAP - 1;
    memcpy(s_tx[slot], s, (size_t)copy);
    s_tx[slot][copy] = '\0';
    s_tx_len[slot] = copy;
    s_tx_count++;
    portEXIT_CRITICAL(&s_mux);
}

bool net_remote_take_line(char *out, int cap) {
    bool got;
    portENTER_CRITICAL(&s_mux);
    got = remote_lines_pop(&s_lines, out, cap);
    portEXIT_CRITICAL(&s_mux);
    return got;
}

void net_remote_post_snapshot(const uint8_t *frame, size_t n) {
    if (!s_snap || !frame) return;
    size_t copy = n < SNAP_CAP ? n : SNAP_CAP;
    portENTER_CRITICAL(&s_mux);
    memcpy(s_snap, frame, copy);
    s_snap_len = copy;
    s_snap_pending = true;
    portEXIT_CRITICAL(&s_mux);
}

void net_remote_disconnect(void) {
    portENTER_CRITICAL(&s_mux);
    s_close_req = true;
    portEXIT_CRITICAL(&s_mux);
}

void net_remote_poll(tank_t *t) {
    if (!s_active || s_failed) return;
    if (!ble_tank_frame_offer(&s_frame, t)) return;
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    if (!ble_tank_frame_due(&s_frame, now, REMOTE_TANK_PERIOD_MS)) return;
    static uint8_t frame[TANK_SNAPSHOT_FRAME_CAP];
    size_t flen = 0;
    if (ble_tank_frame_take(&s_frame, frame, sizeof frame, &flen))
        net_remote_post_snapshot(frame, flen);
}

/* ---- remote task side: socket, framing, state machine ---- */

static int send_all(int fd, const uint8_t *buf, size_t n) {
    size_t off = 0;
    while (off < n) {
        int r = send(fd, (const char *)buf + off, (int)(n - off), 0);
        if (r < 0) {
            if (errno == EAGAIN || errno == EINTR) continue;
            return -1;
        }
        off += (size_t)r;
    }
    return 0;
}

static int send_frame(int fd, uint8_t type, const uint8_t *pay, uint16_t len) {
    uint8_t hdr[3];
    hdr[0] = type;
    hdr[1] = (uint8_t)(len & 0xff);
    hdr[2] = (uint8_t)(len >> 8);
    if (send_all(fd, hdr, 3) < 0) return -1;
    if (len && send_all(fd, pay, len) < 0) return -1;
    return 0;
}

static void drop_client_locked(void) {
    if (s_client >= 0) { close(s_client); s_client = -1; }
    s_state = ST_LISTEN;
    s_active = false;
    s_close_req = false;
    s_rx_len = 0;
}

static void close_client(void) {
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
    portENTER_CRITICAL(&s_mux);
    drop_client_locked();
    portEXIT_CRITICAL(&s_mux);
}

/* Drain the TX ring and the pending snapshot into the client (remote task). */
static void drain_tx(int fd) {
    for (;;) {
        portENTER_CRITICAL(&s_mux);
        if (s_tx_count == 0) { portEXIT_CRITICAL(&s_mux); break; }
        int slot = s_tx_head;
        char *line = s_tx[slot];
        int len = s_tx_len[slot];
        s_tx_head = (s_tx_head + 1) % TX_SLOTS;
        s_tx_count--;
        portEXIT_CRITICAL(&s_mux);
        send_frame(fd, RT_LINE, (const uint8_t *)line, (uint16_t)len);
    }
    portENTER_CRITICAL(&s_mux);
    if (s_snap_pending) {
        send_frame(fd, RT_SNAPSHOT, s_snap, (uint16_t)s_snap_len);
        s_snap_pending = false;
    }
    portEXIT_CRITICAL(&s_mux);
}

static void handle_frame(uint8_t type, const uint8_t *pay, uint16_t len) {
    if (type == RT_PING) {
        if (s_client >= 0) send_frame(s_client, RT_PONG, NULL, 0);
        s_last_ping_us = esp_timer_get_time();
        return;
    }
    if (s_state == ST_WAIT_AUTH && type == RT_AUTH) {
        char tok[33];
        int n = len < 32 ? (int)len : 32;
        memcpy(tok, pay, (size_t)n);
        tok[n] = '\0';
        if (len == 32 && strcmp(tok, net_remote_token()) == 0) {
            s_state = ST_READY;
            s_active = true;
            s_last_ping_us = esp_timer_get_time();
            esp_wifi_set_ps(WIFI_PS_NONE);
            const char *ok = "{\"ok\":1}";
            send_frame(s_client, RT_LINE, (const uint8_t *)ok, (uint16_t)strlen(ok));
        } else {
            s_close_req = true;   // the remote task closes on a bad AUTH
        }
        return;
    }
    if (s_state == ST_READY && type == RT_LINE && len > 0)
        remote_lines_feed(&s_lines, pay, len);
}

/* Parse complete frames out of s_rx; stage them, then handle outside the lock. */
static void parse_rx(void) {
#define STAGE_MAX 4
    static struct { uint8_t type; uint16_t len; uint8_t pay[REMOTE_LINE_CAP]; } stage[STAGE_MAX];
    int staged = 0;

    portENTER_CRITICAL(&s_mux);
    size_t off = 0;
    while (s_rx_len - off >= 3 && staged < STAGE_MAX) {
        uint8_t type = s_rx[off];
        uint16_t len = (uint16_t)s_rx[off + 1] | ((uint16_t)s_rx[off + 2] << 8);
        if (len > sizeof s_rx - 3 || s_rx_len - off < (size_t)3 + len) break;
        stage[staged].type = type;
        stage[staged].len = len < REMOTE_LINE_CAP ? len : REMOTE_LINE_CAP;
        memcpy(stage[staged].pay, s_rx + off + 3, stage[staged].len);
        staged++;
        off += 3 + len;
    }
    if (off) { memmove(s_rx, s_rx + off, s_rx_len - off); s_rx_len -= off; }
    portEXIT_CRITICAL(&s_mux);

    for (int i = 0; i < staged; i++)
        handle_frame(stage[i].type, stage[i].pay, stage[i].len);
#undef STAGE_MAX
}

static int open_listen(void) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct timeval tv = { .tv_sec = 0, .tv_usec = 200000 };   /* SO_SNDTIMEO 200 ms */
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons((uint16_t)CONFIG_POCKET_TANK_REMOTE_PORT);
    if (bind(fd, (struct sockaddr *)&a, sizeof a) < 0 || listen(fd, 1) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void remote_task(void *arg) {
    (void)arg;
    char ip[32];

    for (;;) {
        int64_t now_ms = esp_timer_get_time() / 1000;

        if (!net_port_ip(ip, sizeof ip)) {
            close_client();
            if (s_listen >= 0) { close(s_listen); s_listen = -1; }
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        if (net_port_internal_free() < START_MIN_FREE) {
            ESP_LOGW(TAG, "remote: skip start, internal free %d < %d",
                     net_port_internal_free(), START_MIN_FREE);
            if (s_listen >= 0) { close(s_listen); s_listen = -1; }
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        if (s_listen < 0) {
            s_listen = open_listen();
            if (s_listen < 0) { vTaskDelay(pdMS_TO_TICKS(1000)); continue; }
            ESP_LOGI(TAG, "remote: listening on %s:%d", ip, CONFIG_POCKET_TANK_REMOTE_PORT);
        }

        fd_set rs;
        FD_ZERO(&rs);
        FD_SET(s_listen, &rs);
        bool snap_pending;
        portENTER_CRITICAL(&s_mux); snap_pending = s_snap_pending; portEXIT_CRITICAL(&s_mux);
        struct timeval tv = { .tv_sec = 0, .tv_usec = (snap_pending ? SELECT_SNAP_MS : SELECT_IDLE_MS) * 1000 };
        int sel = select(s_listen + 1, &rs, NULL, NULL, &tv);
        if (sel > 0 && FD_ISSET(s_listen, &rs)) {
            int c = accept(s_listen, NULL, NULL);
            if (c >= 0) {
                if (s_client >= 0) { close(c); }               /* one client; reject the second */
                else {
                    s_client = c;
                    int one = 1;
                    setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
                    s_state_us = esp_timer_get_time();
                    char hello[96];
                    int hl = snprintf(hello, sizeof hello,
                                      "{\"v\":1,\"name\":\"PocketReef\",\"port\":%d}",
                                      CONFIG_POCKET_TANK_REMOTE_PORT);
                    send_frame(s_client, RT_HELLO, (const uint8_t *)hello, (uint16_t)hl);
                    s_state = ST_WAIT_AUTH;
                    s_last_ping_us = esp_timer_get_time();
                }
            }
        }

        if (s_client >= 0) {
            if (now_ms - s_last_gate_ms >= RETRY_GATE_MS) {
                s_last_gate_ms = now_ms;
                if (net_port_internal_free() < RUN_MIN_FREE) {
                    ESP_LOGW(TAG, "remote: low RAM %d < %d, dropping client",
                             net_port_internal_free(), RUN_MIN_FREE);
                    net_remote_disconnect();
                }
            }
            if (s_close_req) { close_client(); continue; }

            int64_t now_us = esp_timer_get_time();
            if (s_state == ST_WAIT_AUTH && now_us - s_state_us > AUTH_TIMEOUT_MS * 1000) {
                close_client();
                continue;
            }
            if (s_state == ST_READY && now_us - s_last_ping_us > PING_TIMEOUT_MS * 1000) {
                close_client();
                continue;
            }

            int r = recv(s_client, (char *)s_rx_tmp, sizeof s_rx_tmp, 0);
            if (r == 0) { close_client(); continue; }
            if (r < 0) {
                if (errno != EAGAIN && errno != EINTR) { close_client(); continue; }
            } else {
                portENTER_CRITICAL(&s_mux);
                if ((size_t)r <= sizeof s_rx - s_rx_len) {
                    memcpy(s_rx + s_rx_len, s_rx_tmp, (size_t)r);
                    s_rx_len += (size_t)r;
                }
                portEXIT_CRITICAL(&s_mux);
                parse_rx();
            }
            drain_tx(s_client);
        }
    }
}

void net_remote_start(void) {
    if (s_started || s_failed) return;
    s_started = true;

    s_snap = heap_caps_malloc(SNAP_CAP, MALLOC_CAP_SPIRAM);
    if (!s_snap) s_snap = malloc(SNAP_CAP);
    for (int i = 0; i < TX_SLOTS; i++) {
        s_tx[i] = heap_caps_malloc(TX_CAP, MALLOC_CAP_SPIRAM);
        if (!s_tx[i]) s_tx[i] = malloc(TX_CAP);
    }
    if (!s_snap || !s_tx[0] || !s_tx[1]) {
        s_failed = true;
        ESP_LOGW(TAG, "remote: buffer alloc failed, transport off");
        return;
    }
    remote_lines_init(&s_lines);
    if (xTaskCreatePinnedToCore(remote_task, "remote", REMOTE_STACK, NULL,
                                REMOTE_PRIO, &s_task, REMOTE_CORE) != pdPASS) {
        s_failed = true;
        ESP_LOGW(TAG, "remote: task create failed, transport off");
    }
}
