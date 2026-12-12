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
 *     double-buffer mailbox and pushes reply lines to the TX ring;
 *   - the socket is closed only by the remote task; net_remote_disconnect()
 *     just sets a flag.
 *
 * Hard rules (the 79e57b5 bench failures, fixed here):
 *   - the client fd is non-blocking and lives in the select() read/write
 *     sets; recv() never blocks the task, so close requests and AUTH/PING
 *     timeouts still run while a client is silent;
 *   - a dead client (recv 0, recv error, bad AUTH, AUTH/PING timeout) calls
 *     close_client() and resets s_client=-1, so the next connection gets a
 *     fresh HELLO; a single send failure instead drops that frame and keeps
 *     the link — close only after TX_FAIL_LIMIT consecutive failures or a
 *     TX_STALL_MS write stall;
 *   - send_all() waits on select-writable (or yields) on EAGAIN, never busy
 *     spins; a send error drops the frame but does not by itself kill the link;
 *   - the snapshot mailbox swaps slot/length under the lock only; the PSRAM
 *     memcpy happens outside the critical section (tank task writes the
 *     spare, remote task copies out to a PSRAM staging slot before sending).
 *
 * RAM gates (measured on the 79e57b5 wifi image: app_main done internal heap
 * 17 KB free / largest 10 KB; running internal ~14 KB; NO_RADIO image 152 KB):
 * START_MIN_FREE keeps a wide boot margin, RUN_MIN_FREE drops a client that
 * pushes internal RAM below the floor. TX ring and both snapshot mailbox
 * slots live in PSRAM, falling back to internal RAM; any buffer failure
 * keeps the transport off rather than starving the tank.
 */
#include "net_remote.h"

#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_heap_caps.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

#include "ble_tank_frame.h"
#include "remote_ring.h"

#ifndef CONFIG_POCKET_TANK_REMOTE_PORT
#define CONFIG_POCKET_TANK_REMOTE_PORT 8266
#endif
#ifndef CONFIG_LWIP_TCP_WND_DEFAULT
#define CONFIG_LWIP_TCP_WND_DEFAULT 0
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
/* The widened LwIP SND_BUF/WND (sdkconfig.supermini-wifi) add ~3 KB of
 * per-socket internal heap; START_MIN_FREE keeps that on top of the old boot
 * margin so the listener does not start into a starving heap. */
#define START_MIN_FREE        9216   /* internal bytes needed to start the listener */
#define RUN_MIN_FREE          3072   /* below this a connected client is dropped */
#define RETRY_GATE_MS         30000
#define REMOTE_STACK          3072
#define REMOTE_PRIO           4
#define REMOTE_CORE           1

#define TX_SLOTS 2
#define TX_CAP   2176                 /* one UI response (<= UI_RESP_CAP 2048) fits a slot */
#define SNAP_CAP TANK_SNAPSHOT_FRAME_CAP
/* Incoming frames are AUTH(32) / LINE(<= REMOTE_LINE_CAP) / PING(0): the RX
 * accumulator never holds a snapshot, so it stays small in internal RAM. */
#define RX_CAP   (REMOTE_LINE_CAP + 3)
#define RX_SCRATCH 256
/* send_all waits this long for the socket to become writable; that deadline
 * is per frame, not per byte. 800 ms covers the ~190 ms RTT coex link even
 * when a 2.7 KB snapshot needs two window rounds. */
#define SEND_WAIT_MS 800
/* A single failed send drops that frame only; the link is closed only after
 * this many consecutive failures, or once this long has passed with no
 * successful write at all (stall). */
#define TX_FAIL_LIMIT         5
#define TX_STALL_MS           5000

static const char *TAG = "net_remote";

/* net_port seam (net_port_esp.c / net_port_stub.c): no shared header today. */
extern bool net_port_ip(char *out, size_t cap);
extern int  net_port_internal_free(void);

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static remote_lines_t s_lines;

static char  *s_tx[TX_SLOTS];
static int    s_tx_len[TX_SLOTS];
static int    s_tx_head, s_tx_count;

/* Double-buffer snapshot mailbox. s_snap_idx names the slot the remote task
 * may read; the tank task always fills the spare, then swaps under the lock. */
static uint8_t *s_snap[2];
static size_t   s_snap_len[2];
static int      s_snap_idx;
static bool     s_snap_pending;
/* Remote-task staging: a PSRAM copy of the pending frame, so the mailbox
 * slot can keep rotating while this frame is on the wire. */
static uint8_t *s_snap_tx;

static ble_tank_frame_t s_frame;

static int  s_client = -1;
static int  s_listen = -1;
static int  s_close_fd = -1;   /* detached under the lock, closed outside it */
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
static int64_t s_dbg_last_ms;   /* temp diagnostic: 500 ms status cadence */
static char  s_token[33];
static bool  s_token_loaded;

/* Send-failure bookkeeping (remote task only). A dropped frame does not kill
 * the link; only TX_FAIL_LIMIT consecutive failures, or TX_STALL_MS with no
 * successful write at all, closes the client. */
static int     s_line_drop;     /* reply LINE frames dropped on send failure */
static int     s_snap_drop;     /* snapshot frames dropped on send failure */
static int     s_send_fail;     /* consecutive send failures */
static int64_t s_last_send_ok_us;

/* RX accumulation (remote task only, guarded by s_mux) */
static uint8_t s_rx[RX_CAP + 16];
static size_t  s_rx_len;
static uint8_t s_rx_tmp[RX_SCRATCH];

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

void net_remote_token_reset(void) {
    ESP_LOGI(TAG, "remote: token reset verb: disconnecting link");
    token_regenerate();
    net_remote_disconnect();
}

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
    /* No large memcpy under the lock: pick the spare slot, copy into it
     * outside the critical section, then swap the mailbox pointer/len under
     * the lock. The remote task only ever reads the other slot. */
    if (!s_snap[0] || !s_snap[1] || !frame) return;
    int spare;
    portENTER_CRITICAL(&s_mux);
    spare = 1 - s_snap_idx;
    portEXIT_CRITICAL(&s_mux);
    size_t copy = n < SNAP_CAP ? n : SNAP_CAP;
    memcpy(s_snap[spare], frame, copy);
    portENTER_CRITICAL(&s_mux);
    s_snap_len[spare] = copy;
    s_snap_idx = spare;
    s_snap_pending = true;
    portEXIT_CRITICAL(&s_mux);
}

void net_remote_disconnect(void) {
    ESP_LOGI(TAG, "remote: close requested (external disconnect)");
    portENTER_CRITICAL(&s_mux);
    s_close_req = true;
    portEXIT_CRITICAL(&s_mux);
}

void net_remote_poll(tank_t *t) {
    if (!s_active || s_failed) return;
    if (!ble_tank_frame_offer(&s_frame, t)) return;
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    if (!ble_tank_frame_due(&s_frame, now, REMOTE_TANK_PERIOD_MS)) return;
    int spare;
    portENTER_CRITICAL(&s_mux);
    spare = 1 - s_snap_idx;
    portEXIT_CRITICAL(&s_mux);
    size_t flen = 0;
    if (ble_tank_frame_take(&s_frame, s_snap[spare], SNAP_CAP, &flen)) {
        portENTER_CRITICAL(&s_mux);
        s_snap_len[spare] = flen;
        s_snap_idx = spare;
        s_snap_pending = true;
        portEXIT_CRITICAL(&s_mux);
    }
}

/* ---- remote task side: socket, framing, state machine ---- */

/* Non-blocking write. On EAGAIN/EWOULDBLOCK/EINTR wait for writable through
 * select() (an 800 ms deadline per frame) instead of spinning.
 * Returns 0 on full write; -1 on a hard write error (errno kept); -2 when
 * the writable wait timed out. The caller drops that frame but keeps the link. */
static int send_all(int fd, const uint8_t *buf, size_t n) {
    size_t off = 0;
    while (off < n) {
        int r = send(fd, (const char *)buf + off, (int)(n - off), 0);
        if (r >= 0) { off += (size_t)r; continue; }
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            fd_set ws;
            FD_ZERO(&ws);
            FD_SET(fd, &ws);
            struct timeval wtv = { .tv_sec = 0, .tv_usec = SEND_WAIT_MS * 1000 };
            if (select(fd + 1, NULL, &ws, NULL, &wtv) <= 0) {
                ESP_LOGI(TAG, "remote: send wait timeout waited=%dms", SEND_WAIT_MS);
                return -2;
            }
            continue;
        }
        return -1;
    }
    return 0;
}

/* Send one framed message. Propagates the send_all code (0 / -1 / -2) and
 * prints the failure reason, type, length and errno so a dropped frame leaves
 * a trace on the serial log. */
static int send_frame(int fd, uint8_t type, const uint8_t *pay, uint16_t len) {
    uint8_t hdr[3];
    hdr[0] = type;
    hdr[1] = (uint8_t)(len & 0xff);
    hdr[2] = (uint8_t)(len >> 8);
    int rc = send_all(fd, hdr, 3);
    if (rc == 0 && len) rc = send_all(fd, pay, len);
    if (rc != 0) {
        ESP_LOGI(TAG, "remote: send fail reason=%s type=%d len=%d errno=%d",
                 rc == -2 ? "tx-timeout" : "tx-err", (int)type, (int)len, errno);
    }
    return rc;
}

/* Locked state detach only: the client fd is parked in s_close_fd and closed
 * in close_client() after the lock drops. lwIP shutdown/close waits on the
 * tcpip thread/mailbox and must not spin with interrupts held inside the
 * critical section (that wait is what raised the CPU interrupt WDT). */
static void drop_client_locked(void) {
    if (s_client >= 0) { s_close_fd = s_client; s_client = -1; }
    s_state = ST_LISTEN;
    s_active = false;
    s_close_req = false;
    s_rx_len = 0;
    /* Drop anything queued for the dead session: a reconnect must not see a
     * previous reply line or snapshot frame. */
    s_tx_head = 0;
    s_tx_count = 0;
    s_snap_pending = false;
    remote_lines_init(&s_lines);
    /* Session-scoped failure counters reset on detach. */
    s_line_drop = 0;
    s_snap_drop = 0;
    s_send_fail = 0;
    s_last_send_ok_us = 0;
}

/* Record one failed frame; bump the consecutive failure count. Returns true
 * once the consecutive limit or the write stall (no success for TX_STALL_MS)
 * is hit, so the caller closes the link only on a real outage. */
static bool send_failure_is_limit(uint8_t type) {
    if (type == RT_SNAPSHOT) s_snap_drop++; else s_line_drop++;
    s_send_fail++;
    int64_t now = esp_timer_get_time();
    bool stall = s_last_send_ok_us != 0 && now - s_last_send_ok_us >= TX_STALL_MS * 1000;
    return s_send_fail >= TX_FAIL_LIMIT || stall;
}

/* Locked detach happens under the mux; the fd is closed outside it. `reason`
 * names the path that dropped the client and is printed in the trace. */
static void close_client(const char *reason) {
    int fd;
    portENTER_CRITICAL(&s_mux);
    drop_client_locked();
    fd = s_close_fd;
    s_close_fd = -1;
    portEXIT_CRITICAL(&s_mux);
    if (fd >= 0) {
        /* shutdown first so the peer sees FIN/RST instead of a half-open
         * socket: a bare close on this link can leave the peer hanging. */
        shutdown(fd, SHUT_RDWR);
        close(fd);
    }
    ESP_LOGI(TAG, "remote: drop client reason=%s fd=%d", reason, fd);
}

/* Drain the TX ring into the client (remote task). A failed send drops that
 * frame and keeps the link; the client is closed only when send_failure_is_limit()
 * reports a real outage (consecutive failures or write stall). Returns false
 * after that close. */
static bool drain_tx(int fd) {
    for (;;) {
        portENTER_CRITICAL(&s_mux);
        if (s_tx_count == 0) { portEXIT_CRITICAL(&s_mux); return true; }
        int slot = s_tx_head;
        char *line = s_tx[slot];
        int len = s_tx_len[slot];
        s_tx_head = (s_tx_head + 1) % TX_SLOTS;
        s_tx_count--;
        portEXIT_CRITICAL(&s_mux);
        if (send_frame(fd, RT_LINE, (const uint8_t *)line, (uint16_t)len) == 0) {
            s_send_fail = 0;
            s_last_send_ok_us = esp_timer_get_time();
            continue;
        }
        /* frame dropped; stop this round unless the outage limit is hit */
        if (send_failure_is_limit(RT_LINE)) { close_client("tx-stall"); return false; }
        return true;
    }
}

/* Drain the pending snapshot mailbox (remote task). The frame is copied to
 * the PSRAM staging slot before the mailbox slot can rotate again. A failed
 * send clears the stale pending frame only; the link is closed on the same
 * consecutive/stall limit as drain_tx(). */
static void drain_snapshot(int fd) {
    int idx;
    size_t len;
    portENTER_CRITICAL(&s_mux);
    if (!s_snap_pending) { portEXIT_CRITICAL(&s_mux); return; }
    idx = s_snap_idx;
    len = s_snap_len[idx];
    portEXIT_CRITICAL(&s_mux);
    if (!s_snap_tx) return;
    memcpy(s_snap_tx, s_snap[idx], len);   /* PSRAM -> PSRAM, outside the lock */
    if (send_frame(fd, RT_SNAPSHOT, s_snap_tx, (uint16_t)len) == 0) {
        s_send_fail = 0;
        s_last_send_ok_us = esp_timer_get_time();
    } else if (send_failure_is_limit(RT_SNAPSHOT)) {
        close_client("snap-stall");
    }
    portENTER_CRITICAL(&s_mux);
    s_snap_pending = false;
    portEXIT_CRITICAL(&s_mux);
}

static void handle_frame(uint8_t type, const uint8_t *pay, uint16_t len) {
    if (type == RT_PING) {
        if (s_client >= 0) {
            if (send_frame(s_client, RT_PONG, NULL, 0) < 0) {
                if (send_failure_is_limit(RT_PONG)) close_client("pong-stall");
                return;
            }
            s_send_fail = 0;
            s_last_send_ok_us = esp_timer_get_time();
        }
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
            const char *ok = "{\"ok\":1}";
            if (send_frame(s_client, RT_LINE, (const uint8_t *)ok, (uint16_t)strlen(ok)) < 0) {
                if (send_failure_is_limit(RT_LINE)) close_client("auth-ok-stall");
                return;
            }
            s_send_fail = 0;
            s_last_send_ok_us = esp_timer_get_time();
        } else {
            close_client("bad-auth");   /* bad AUTH: drop the client, free the slot for the next */
        }
        return;
    }
    if (s_state == ST_READY && type == RT_LINE && len > 0)
        remote_lines_feed(&s_lines, pay, len);
}

/* Parse complete frames out of s_rx; stage them, then handle outside the lock.
 * The critical section only moves small staged bytes and the accumulator tail;
 * no PSRAM or snapshot copy runs here. */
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

static int set_nonblock(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return -1;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static int open_listen(void) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons((uint16_t)CONFIG_POCKET_TANK_REMOTE_PORT);
    if (bind(fd, (struct sockaddr *)&a, sizeof a) < 0 || listen(fd, 3) < 0) {
        close(fd);
        return -1;
    }
    if (set_nonblock(fd) < 0) { close(fd); return -1; }   /* accept() drains to EAGAIN */
    return fd;
}

static void remote_task(void *arg) {
    (void)arg;
    char ip[32];

    for (;;) {
        int64_t now_ms = esp_timer_get_time() / 1000;

        if (!net_port_ip(ip, sizeof ip)) {
            close_client("ip-lost");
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

        bool tx_pending, snap_pending;
        portENTER_CRITICAL(&s_mux);
        tx_pending = s_tx_count > 0;
        snap_pending = s_snap_pending;
        portEXIT_CRITICAL(&s_mux);

        fd_set rs, ws;
        FD_ZERO(&rs);
        FD_ZERO(&ws);
        FD_SET(s_listen, &rs);
        int maxfd = s_listen;
        if (s_client >= 0) {
            FD_SET(s_client, &rs);
            if (tx_pending || snap_pending) FD_SET(s_client, &ws);
            if (s_client > maxfd) maxfd = s_client;
        }
        /* temp diagnostic: capture the pre-select membership before select()
         * may touch the sets; logged on the 500 ms cadence below. */
        int dbg_maxfd = maxfd;
        int dbg_lfd_in = FD_ISSET(s_listen, &rs);
        int dbg_cfd_in = s_client >= 0 ? FD_ISSET(s_client, &rs) : 0;
        int dbg_cfd_wr = s_client >= 0 ? FD_ISSET(s_client, &ws) : 0;
        struct timeval tv = { .tv_sec = 0, .tv_usec = (snap_pending ? SELECT_SNAP_MS : SELECT_IDLE_MS) * 1000 };
        int sel = select(maxfd + 1, &rs, &ws, NULL, &tv);
        if (sel < 0) {
            ESP_LOGI(TAG, "remote: select errno=%d", errno);
            vTaskDelay(1); continue;
        }
        if (now_ms - s_dbg_last_ms >= 500) {
            s_dbg_last_ms = now_ms;
            ESP_LOGI(TAG, "remote: st=%d rx=%zu sel=%d tx=%d snap=%d lfd=%d cfd=%d drop=%d fails=%d wnd=%d",
                     s_state, s_rx_len, sel, s_tx_count, snap_pending, s_listen, s_client,
                     s_line_drop + s_snap_drop, s_send_fail,
                     CONFIG_LWIP_TCP_WND_DEFAULT);
            ESP_LOGI(TAG, "remote: select pre maxfd=%d lfd_in=%d cfd_in=%d cfd_wr=%d",
                     dbg_maxfd, dbg_lfd_in, dbg_cfd_in, dbg_cfd_wr);
        }

        if (FD_ISSET(s_listen, &rs)) {
            for (;;) {
                int c = accept(s_listen, NULL, NULL);
                if (c < 0) {
                    if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
                        ESP_LOGI(TAG, "remote: accept errno=%d", errno);  /* temp diagnostic */
                    break;
                }
                ESP_LOGI(TAG, "remote: accept c=%d", c);   /* temp diagnostic */
                /* Later client takes the slot: a stale half-open link must not
                 * block a fresh connection. Drop the old fd and its buffers. */
                if (s_client >= 0) close_client("accept-takeover");
                int nb = set_nonblock(c);
                ESP_LOGI(TAG, "remote: accept c=%d nonblock=%d", c, nb);  /* temp diagnostic */
                if (nb < 0) { close(c); continue; }
                int one = 1;
                setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
                s_client = c;
                s_state_us = esp_timer_get_time();
                char hello[96];
                int hl = snprintf(hello, sizeof hello,
                                  "{\"v\":1,\"name\":\"PocketReef\",\"port\":%d}",
                                  CONFIG_POCKET_TANK_REMOTE_PORT);
                int hrc = send_frame(s_client, RT_HELLO, (const uint8_t *)hello, (uint16_t)hl);
                ESP_LOGI(TAG, "remote: hello send rc=%d", hrc);  /* temp diagnostic */
                if (hrc < 0) { close_client("hello-err"); continue; }
                s_state = ST_WAIT_AUTH;
                s_last_ping_us = esp_timer_get_time();
            }
        }

        if (s_client < 0) continue;

        /* RAM gate runs on the 30 s retry cadence; a drop inside the first
         * second of a session cannot be this path. */
        if (now_ms - s_last_gate_ms >= RETRY_GATE_MS) {
            s_last_gate_ms = now_ms;
            if (net_port_internal_free() < RUN_MIN_FREE) {
                ESP_LOGW(TAG, "remote: low RAM %d < %d, dropping client",
                         net_port_internal_free(), RUN_MIN_FREE);
                close_client("ram-gate");
            }
        }
        if (s_close_req) { close_client("close-req"); continue; }

        int64_t now_us = esp_timer_get_time();
        if (s_state == ST_WAIT_AUTH && now_us - s_state_us > AUTH_TIMEOUT_MS * 1000) {
            close_client("auth-timeout");
            continue;
        }
        if (s_state == ST_READY && now_us - s_last_ping_us > PING_TIMEOUT_MS * 1000) {
            close_client("ping-timeout");
            continue;
        }

        if (FD_ISSET(s_client, &rs)) {
            int r = recv(s_client, (char *)s_rx_tmp, sizeof s_rx_tmp, 0);
            ESP_LOGI(TAG, "remote: recv r=%d errno=%d cfd_rs=%d",
                     r, errno, (int)FD_ISSET(s_client, &rs));   /* temp diagnostic */
            if (r == 0) { close_client("recv-eof"); continue; }
            if (r < 0) {
                if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) { close_client("recv-err"); continue; }
            } else {
                portENTER_CRITICAL(&s_mux);
                if ((size_t)r <= sizeof s_rx - s_rx_len) {
                    memcpy(s_rx + s_rx_len, s_rx_tmp, (size_t)r);
                    s_rx_len += (size_t)r;
                }
                portEXIT_CRITICAL(&s_mux);
                parse_rx();
            }
        }
        if (s_client < 0) continue;

        if (!drain_tx(s_client)) continue;
        if (s_client < 0) continue;
        drain_snapshot(s_client);
    }
}

void net_remote_start(void) {
    if (s_started || s_failed) return;
    s_started = true;

    s_snap[0] = heap_caps_malloc(SNAP_CAP, MALLOC_CAP_SPIRAM);
    if (!s_snap[0]) s_snap[0] = malloc(SNAP_CAP);
    s_snap[1] = heap_caps_malloc(SNAP_CAP, MALLOC_CAP_SPIRAM);
    if (!s_snap[1]) s_snap[1] = malloc(SNAP_CAP);
    s_snap_tx = heap_caps_malloc(SNAP_CAP, MALLOC_CAP_SPIRAM);
    if (!s_snap_tx) s_snap_tx = malloc(SNAP_CAP);
    for (int i = 0; i < TX_SLOTS; i++) {
        s_tx[i] = heap_caps_malloc(TX_CAP, MALLOC_CAP_SPIRAM);
        if (!s_tx[i]) s_tx[i] = malloc(TX_CAP);
    }
    if (!s_snap[0] || !s_snap[1] || !s_snap_tx || !s_tx[0] || !s_tx[1]) {
        s_failed = true;
        ESP_LOGW(TAG, "remote: buffer alloc failed, transport off");
        return;
    }
    if (!ble_tank_frame_alloc(&s_frame)) {
        s_failed = true;
        ESP_LOGW(TAG, "remote: frame slot alloc failed, transport off");
        return;
    }
    remote_lines_init(&s_lines);
    if (xTaskCreatePinnedToCore(remote_task, "remote", REMOTE_STACK, NULL,
                                REMOTE_PRIO, &s_task, REMOTE_CORE) != pdPASS) {
        s_failed = true;
        ESP_LOGW(TAG, "remote: task create failed, transport off");
    }
}
