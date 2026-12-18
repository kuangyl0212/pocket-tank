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
 *     fresh HELLO; a send that wrote nothing drops the frame and keeps the link.
 *     A partial write is staged in its pending slot with its offset and resumed
 *     on the next writable round, never closed; the snapshot and control
 *     (PONG / reply LINE) slots are independent, so a lingering snapshot never
 *     holds up the heartbeat. The link closes only on a hard write error or a
 *     TX_STALL_MS stall (no progress for 5 s);
 *   - the pending writer is non-blocking: on EAGAIN it leaves the frame pending
 *     and waits for the select write set, never busy-spinning or parking on a
 *     fixed wait;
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
#include "ble_tank.h"
#include "remote_ring.h"
#include "remote_txq.h"
#include "net_remote_send.h"
#include "board_identity.h"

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
/* TCP snapshot throttle, own clock. The producer runs once per tank loop; the
 * loop cadence (not this timer) is the real ceiling. Keep the period under a
 * single loop iteration so a 167 ms clock that straddled two ~130 ms iterations
 * did not halve the offer rate to ~3.8 Hz; 100 ms lets every loop tick publish
 * when the loop itself sustains ≥5 Hz, latest-wins mailbox absorbs the rest. */
#define REMOTE_TANK_PERIOD_MS 100u
#define AUTH_TIMEOUT_MS       2000
/* Inbound PING watchdog: the App heartbeats every 5 s. 30 s tolerates several
 * schedule/coex jitter cycles before declaring the link dead. */
#define PING_TIMEOUT_MS       30000
/* A pending snapshot: drain it fast. The remote task cycles select -> drain TX
 * -> drain snapshot; a short timeout keeps the drain cadence high instead of
 * waiting an idle round before noticing a freshly posted frame. */
#define SELECT_SNAP_MS        50
#define SELECT_IDLE_MS        50
/* The widened LwIP SND_BUF/WND (sdkconfig.supermini-wifi) add ~3 KB of
 * per-socket internal heap; START_MIN_FREE keeps that on top of the old boot
 * margin so the listener does not start into a starving heap. */
#define START_MIN_FREE        9216   /* internal bytes needed to start the listener */
#define RUN_MIN_FREE          3072   /* below this a connected client is dropped */
#define RETRY_GATE_MS         30000
/* The remote task walks select -> drain -> pending-flush and logs through
 * ESP_LOGI; that deepest frame plus printf formatting already ran close to the
 * old 3072 B stack, which overflowed after ~176 s of steady load. Double it;
 * the trace's `stk=` field reports the remaining high-water mark. */
#define REMOTE_STACK          6144
/* Above bake (6) / school (5): with the task at 4, a scene change or a feed
 * burst starves drain for long enough that the TCP window fills and the
 * snapshot stream stops - measured 2026-12-13 as drain/s=0 with ovr/drop
 * climbing and 4 heartbeat timeouts in a 10 min soak. At 7 the same soak held
 * 7.9 Hz with zero fallbacks and display stayed 7.7 fps. */
#define REMOTE_PRIO           7
#define REMOTE_CORE           1

#define TX_CAP   2176                 /* one UI response (<= UI_RESP_CAP 2048) fits a slot */
#define SNAP_CAP TANK_SNAPSHOT_FRAME_CAP
/* Incoming frames are AUTH(32) / LINE(<= REMOTE_LINE_CAP) / PING(0): the RX
 * accumulator never holds a snapshot, so it stays small in internal RAM. */
#define RX_CAP   (REMOTE_LINE_CAP + 3)
#define RX_SCRATCH 256
/* Backpressure is normal at 7.5 Hz: a busy slot (frame in flight) drops this
 * round's offer but is not a link failure. The link closes only on a real stall
 * - no successful staging/write for the type's threshold. Per-type stall windows
 * tolerate a partial frame crossing several 50 ms select rounds plus a peer
 * GC/reassembly pause; a truly dead link is still detected in seconds. The
 * consecutive-drop limit and the snapshot stall live in net_remote_send.h so the
 * host test pins them: a retry-heavy 2.4G link retries for seconds at a time and
 * must not be mistaken for a dead peer. */
#define TX_FAIL_LIMIT         REMOTE_TX_FAIL_LIMIT
#define TX_STALL_MS           5000   /* pending flush: no write progress on the in-flight frame */
#define LINE_STALL_MS         5000
#define SNAP_STALL_MS         REMOTE_SNAP_STALL_MS
#define PONG_STALL_MS         30000

static const char *TAG = "net_remote";

/* net_port seam (net_port_esp.c / net_port_stub.c): no shared header today. */
extern bool net_port_ip(char *out, size_t cap);
extern int  net_port_internal_free(void);

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static remote_lines_t s_lines;

/* Reply lines queued for the Wi-Fi client: REMOTE_TXQ_SLOTS (8) slots, same depth as the
 * RX line ring. One tank poll can push a reply, the 1 Hz STAT and the 1 Hz EVT ui in the
 * same tick; the old 2-slot ring evicted/dropped them behind the single control pending
 * slot. Protected by s_mux (push in net_remote_reply, take in drain_tx). */
static remote_txq_t s_txq;
static char *s_tx_bufs[REMOTE_TXQ_SLOTS];

/* One resumable frame mid-flight. When the socket buffer fills, the partial
 * frame is kept here with its offset and resumed on the next writable round
 * instead of closing the link. The old close-on-partial policy dropped the link
 * every 30-40 s at the 7.5 Hz snapshot rate; a half frame on the wire is now a
 * resume, never a disconnect. */
#define PEND_CAP      (3 + SNAP_CAP + 8)
#define PEND_CTRL_CAP (3 + REMOTE_LINE_CAP + 8)
/* One half frame staged for a pending slot. The snapshot slot and the control
 * slot (PONG + reply LINE) are independent: a lingering snapshot half-frame
 * must not hold up the heartbeat PONG, and backpressure only ever drops a
 * snapshot, never a control frame. */
typedef struct {
    uint8_t *buf;
    size_t   off;
    size_t   len;
    bool     on;
    int64_t  last_us;
} pend_t;
static pend_t s_pend;        /* snapshot half-frame */
static pend_t s_pend_ctrl;  /* PONG / reply LINE control frames */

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

/* Send-failure bookkeeping (remote task only). A dropped offer (busy/backpressure)
 * does not kill the link; the client closes only after the consecutive-failure
 * backstop or a per-type stall with no successful staging/write. The snapshot
 * and the control stream keep separate counters: a live PONG must not hide a
 * snapshot stream that has been dead for seconds (that would keep the socket
 * open and freeze the mirror with no fallback). */
static int     s_line_drop;     /* reply LINE frames dropped on send failure */
static int     s_snap_drop;     /* snapshot frames dropped on send failure */
static int     s_snap_fail;     /* consecutive snapshot send failures */
static int64_t s_snap_ok_us;    /* last successful snapshot write */
static int     s_ctrl_fail;     /* consecutive LINE/PONG send failures */
static int64_t s_ctrl_ok_us;    /* last successful LINE/PONG write */
static uint32_t s_snap_prod;    /* snapshots posted to the TCP mailbox (latest-wins) */
static uint32_t s_snap_tcp;     /* snapshots sent over TCP */
static uint32_t s_snap_ovr;     /* pending snapshots displaced by a newer offer */
static uint32_t s_prod_mark, s_tcp_mark;   /* rate marks for the pub/s, drain/s trace */
static int64_t  s_rate_last_us;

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
    remote_txq_push(&s_txq, s, len);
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
    bool was_pending;
    portENTER_CRITICAL(&s_mux);
    spare = 1 - s_snap_idx;
    was_pending = s_snap_pending;
    portEXIT_CRITICAL(&s_mux);
    size_t flen = 0;
    if (ble_tank_frame_take(&s_frame, s_snap[spare], SNAP_CAP, &flen)) {
        portENTER_CRITICAL(&s_mux);
        /* A still-unsent pending frame is displaced by this newer offer:
         * latest-wins in the double-buffer, it never reaches the wire. */
        if (was_pending) s_snap_ovr++;
        s_snap_len[spare] = flen;
        s_snap_idx = spare;
        s_snap_pending = true;
        s_snap_prod++;
        portEXIT_CRITICAL(&s_mux);
    }
}

/* ---- remote task side: socket, framing, state machine ---- */

/* Stage one complete frame (header + payload) into the pending slot. Called
 * only when the slot is free. */
static void pend_stage(pend_t *p, uint8_t type, const uint8_t *pay, uint16_t len) {
    p->buf[0] = type;
    p->buf[1] = (uint8_t)(len & 0xff);
    p->buf[2] = (uint8_t)(len >> 8);
    if (len) memcpy(p->buf + 3, pay, len);
    p->len = 3 + len;
    p->off = 0;
    p->on = true;
    p->last_us = esp_timer_get_time();
}

/* Resume the pending frame: non-blocking write from p->off.
 * Returns 1 when fully written, 0 waiting for the socket to become writable,
 * -1 on a hard write error, -2 when the frame stalled (no progress for
 * TX_STALL_MS). A partial write resumes here; one frame's bytes stay
 * contiguous on the wire. */
static int pend_flush(pend_t *p, int fd) {
    if (!p->on) return 1;
    for (;;) {
        int r = send(fd, (char *)p->buf + p->off, (int)(p->len - p->off), 0);
        if (r > 0) {
            p->off += (size_t)r;
            p->last_us = esp_timer_get_time();
            if (p->off >= p->len) { p->on = false; return 1; }
            continue;
        }
        if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) break;
        return -1;
    }
    if (esp_timer_get_time() - p->last_us >= TX_STALL_MS * 1000) return -2;
    return 0;
}

/* A frame is in flight once the first byte has been written (off>0); its
 * remaining bytes must finish before the other slot starts. */
static bool pend_inflight(const pend_t *p) { return p->on && p->off > 0; }

/* Drop a stalled half-frame and restart from the next frame header; never
 * splice another frame's bytes into it. */
static void pend_abort(pend_t *p) {
    p->on = false; p->off = 0; p->len = 0; p->last_us = 0;
}

/* Stage a frame into the given pending slot. Returns SEND_OK when staged,
 * SEND_DROP when the slot is still busy with a frame in flight (the caller
 * drops this offer; the latest-wins snapshot mailbox keeps the newest). */
static int stage_frame(pend_t *p, uint8_t type, const uint8_t *pay, uint16_t len, size_t *out_w) {
    if (p->on) { *out_w = 0; return SEND_DROP; }
    pend_stage(p, type, pay, len);
    *out_w = p->len;
    return SEND_OK;
}

/* Locked state detach only: the client fd is parked in s_close_fd and closed
 * in close_client() after the lock drops. lwIP shutdown/close waits on the
 * tcpip thread/mailbox and must not spin with interrupts held inside the
 * critical section (that wait is what raised the CPU interrupt WDT). */
/* Clear everything tied to one session: queued reply lines, the latest-wins
 * snapshot offer, the RX accumulator/line ring and session counters. Held on
 * the mux; runs on detach and again on a fresh accept so a reused fd never
 * carries a previous session's half frame or stale frame onto the new client. */
static void session_reset_locked(void) {
    s_rx_len = 0;
    /* Drop anything queued for the dead session: a reconnect must not see a
     * previous reply line or snapshot frame. */
    remote_txq_init(&s_txq, s_tx_bufs, REMOTE_TXQ_SLOTS, TX_CAP);
    s_snap_pending = false;
    /* Drop the mid-flight frames on session reset: a reconnect must not resume
     * a frame staged for the old client. */
    s_pend.on = false;  s_pend.off = 0;  s_pend.len = 0;  s_pend.last_us = 0;
    s_pend_ctrl.on = false; s_pend_ctrl.off = 0; s_pend_ctrl.len = 0; s_pend_ctrl.last_us = 0;
    remote_lines_init(&s_lines);
    /* Session-scoped failure counters reset on detach. */
    s_line_drop = 0;
    s_snap_drop = 0;
    s_snap_fail = 0;
    s_snap_ok_us = 0;
    s_ctrl_fail = 0;
    s_ctrl_ok_us = 0;
    s_snap_prod = 0;
    s_snap_tcp = 0;
    s_snap_ovr = 0;
    s_prod_mark = 0; s_tcp_mark = 0; s_rate_last_us = 0;
}

static void drop_client_locked(void) {
    if (s_client >= 0) { s_close_fd = s_client; s_client = -1; }
    s_state = ST_LISTEN;
    s_active = false;
    s_close_req = false;
    session_reset_locked();
}

/* Per-type stall window: a snapshot resumes across several select rounds, so
 * it gets a shorter window than a tiny PONG; the PING inbound watchdog
 * (PING_TIMEOUT_MS) owns the real link-liveness call. */
static int64_t stall_ms_for(uint8_t type) {
    switch (type) {
        case RT_SNAPSHOT: return SNAP_STALL_MS;
        case RT_PONG:     return PONG_STALL_MS;
        default:          return LINE_STALL_MS;
    }
}

/* Record one dropped offer. Busy/backpressure drops accumulate toward the
 * consecutive-failure backstop; the link closes only once the type has had no
 * successful staging/write for its stall window (a real outage), not on a few
 * normal backpressure drops. Snapshots and control frames are counted apart so
 * a live PONG cannot mask a dead snapshot stream. */
static bool send_failure_is_limit(uint8_t type) {
    int64_t now = esp_timer_get_time();
    if (type == RT_SNAPSHOT) {
        s_snap_drop++;
        s_snap_fail++;
        return send_stall_limit((uint32_t)s_snap_fail, now, s_snap_ok_us,
                                stall_ms_for(type), REMOTE_TX_FAIL_LIMIT);
    }
    s_line_drop++;
    s_ctrl_fail++;
    return send_stall_limit((uint32_t)s_ctrl_fail, now, s_ctrl_ok_us,
                            stall_ms_for(type), REMOTE_TX_FAIL_LIMIT);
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
        ESP_LOGI(TAG, "remote: drop client reason=%s fd=%d", reason, fd);
    }
}

/* Drain the TX ring into the client (remote task). Reply lines are staged into
 * the control pending slot; a busy slot drops this round's offer instead of
 * closing. Repeated clean drops only close once the consecutive/stall limit is
 * hit. Returns false after that close. */
static bool drain_tx(void) {
    for (;;) {
        const char *line = NULL;
        int len = 0;
        bool got;
        portENTER_CRITICAL(&s_mux);
        /* A busy control slot (a frame still in flight) leaves the queued line in the
         * ring: the old code popped it, got SEND_DROP from stage_frame and lost it. */
        got = remote_txq_take(&s_txq, !s_pend_ctrl.on, &line, &len);
        portEXIT_CRITICAL(&s_mux);
        if (!got) return true;
        size_t w = 0;
        int res = stage_frame(&s_pend_ctrl, RT_LINE, (const uint8_t *)line, (uint16_t)len, &w);
        if (res == SEND_OK) {
            s_ctrl_fail = 0;
            s_ctrl_ok_us = esp_timer_get_time();
            continue;
        }
        /* pending slot busy: drop this line this round; close only on the
         * consecutive/stall limit. */
        if (send_failure_is_limit(RT_LINE)) { close_client("tx-stall"); return false; }
        return true;
    }
}

/* Drain one pending snapshot mailbox slot (remote task). The frame is copied
 * to the PSRAM staging slot before the mailbox slot can rotate again. A busy
 * pending slot keeps the latest-wins offer in the mailbox; the link closes only
 * on the consecutive/stall limit. Returns true when a frame was processed this
 * call (a new offer may already be pending), false when the mailbox is empty or
 * the link dropped, so the caller can drain a back-to-back burst. */
static bool drain_snapshot(void) {
    int idx;
    size_t len;
    portENTER_CRITICAL(&s_mux);
    if (!s_snap_pending) { portEXIT_CRITICAL(&s_mux); return false; }
    idx = s_snap_idx;
    len = s_snap_len[idx];
    portEXIT_CRITICAL(&s_mux);
    if (!s_snap_tx) return false;
    memcpy(s_snap_tx, s_snap[idx], len);   /* PSRAM -> PSRAM, outside the lock */
    size_t w = 0;
    int res = stage_frame(&s_pend, RT_SNAPSHOT, s_snap_tx, (uint16_t)len, &w);
    if (res == SEND_OK) {
        s_snap_fail = 0;
        s_snap_ok_us = esp_timer_get_time();
        s_snap_tcp++;
        portENTER_CRITICAL(&s_mux);
        s_snap_pending = false;
        portEXIT_CRITICAL(&s_mux);
        return true;
    }
    /* Slot busy with a frame in flight: keep the offer pending in the
     * latest-wins mailbox and retry next round; no new frame interleaves with
     * the partial one on the wire. */
    if (send_failure_is_limit(RT_SNAPSHOT)) { close_client("snap-stall"); return false; }
    return false;
}

static void handle_frame(uint8_t type, const uint8_t *pay, uint16_t len) {
    if (type == RT_PING) {
        if (s_client >= 0) {
            size_t w = 0;
            int res = stage_frame(&s_pend_ctrl, RT_PONG, NULL, 0, &w);
            if (res == SEND_OK) {
                s_ctrl_fail = 0;
                s_ctrl_ok_us = esp_timer_get_time();
            } else {
                if (send_failure_is_limit(RT_PONG)) close_client("pong-stall");
            }
        }
        s_last_ping_us = esp_timer_get_time();
        return;
    }
    if (s_state == ST_WAIT_AUTH && type == RT_AUTH) {
        /* Defensive trim: a client that appends a line ending (or stray space)
         * to the 32-hex token must not be rejected. Strip trailing CR/LF/space
         * before the 32-char length and token compare; AUTH is a fixed-length
         * frame, this never touches the line ring/flush. */
        int tlen = (int)len;
        while (tlen > 0) {
            uint8_t c = pay[tlen - 1];
            if (c == '\r' || c == '\n' || c == ' ' || c == '\t' || c == '\v' || c == '\f') tlen--;
            else break;
        }
        char tok[33];
        int n = tlen < 32 ? tlen : 32;
        memcpy(tok, pay, (size_t)n);
        tok[n] = '\0';
        if (tlen == 32 && strcmp(tok, net_remote_token()) == 0) {
            s_state = ST_READY;
            s_active = true;
            s_last_ping_us = esp_timer_get_time();
            const char *ok = "{\"ok\":1}";
            size_t w = 0;
            int res = stage_frame(&s_pend_ctrl, RT_LINE, (const uint8_t *)ok, (uint16_t)strlen(ok), &w);
            if (res == SEND_OK) {
                s_ctrl_fail = 0;
                s_ctrl_ok_us = esp_timer_get_time();
            } else {
                if (send_failure_is_limit(RT_LINE)) close_client("auth-ok-stall");
            }
        } else {
            /* raw len + last byte make it obvious whether the peer sent a
             * trailing newline (tail=0x0a) vs a wrong token. */
            uint8_t tail = len ? pay[len - 1] : 0;
            ESP_LOGI(TAG, "auth reject len=%d trim=%d tail=0x%02x", (int)len, tlen, tail);
            close_client("bad-auth");   /* bad AUTH: drop the client, free the slot for the next */
        }
        return;
    }
    if (s_state == ST_READY && type == RT_LINE && len > 0) {
        remote_lines_feed(&s_lines, pay, len);
        /* A framed message is one command: a leftover accumulator (no trailing
         * '\n') is flushed as a complete line, so a client that omits the
         * newline never silently loses the command. */
        remote_lines_flush(&s_lines);
    }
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

        bool tx_pending, snap_pending, pend_pending;
        portENTER_CRITICAL(&s_mux);
        tx_pending = remote_txq_count(&s_txq) > 0;
        snap_pending = s_snap_pending;
        portEXIT_CRITICAL(&s_mux);
        pend_pending = s_pend.on || s_pend_ctrl.on;

        fd_set rs, ws;
        FD_ZERO(&rs);
        FD_ZERO(&ws);
        FD_SET(s_listen, &rs);
        int maxfd = s_listen;
        if (s_client >= 0) {
            FD_SET(s_client, &rs);
            if (tx_pending || snap_pending || pend_pending) FD_SET(s_client, &ws);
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
            /* pub/s = mailbox offers produced; drain/s = frames actually sent
             * over TCP. Rates are the delta over this trace interval, so a low
             * pub rate pins the producer (loop cadence / offer throttle) while a
             * high pub but low drain rate pins the send/backpressure side. */
            int64_t now_us = esp_timer_get_time();
            float pub_hz = 0.0f, drain_hz = 0.0f;
            if (s_rate_last_us == 0) {
                s_prod_mark = s_snap_prod; s_tcp_mark = s_snap_tcp;
            } else {
                float el = (float)(now_us - s_rate_last_us) / 1e6f;
                if (el > 0.05f) {
                    pub_hz  = (float)(s_snap_prod - s_prod_mark) / el;
                    drain_hz = (float)(s_snap_tcp - s_tcp_mark) / el;
                }
            }
            s_rate_last_us = now_us;
            s_prod_mark = s_snap_prod; s_tcp_mark = s_snap_tcp;
            /* Remaining stack high-water (bytes) for this task: flags a slow leak
             * or a frame that keeps creeping deeper before the overflow trips. */
            int stk_bytes = (int)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t));
            ESP_LOGI(TAG, "remote: st=%d rx=%zu sel=%d tx=%d snap=%d lfd=%d cfd=%d drop=%d sfail=%d cfail=%d wnd=%d prod=%u tcp=%u ble=%u ovr=%u stk=%d pub/s=%.1f drain/s=%.1f",
                     s_state, s_rx_len, sel, remote_txq_count(&s_txq), snap_pending, s_listen, s_client,
                     s_line_drop + s_snap_drop, s_snap_fail, s_ctrl_fail,
                     CONFIG_LWIP_TCP_WND_DEFAULT,
                     (unsigned)s_snap_prod, (unsigned)s_snap_tcp,
                     (unsigned)ble_tank_stat_ok_frames(), (unsigned)s_snap_ovr,
                     stk_bytes, pub_hz, drain_hz);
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
                /* Fresh session: wipe any residual RX half frame, queued reply
                 * line or prior snapshot offer so the first frame on the wire
                 * is the HELLO below, never a stale one. */
                portENTER_CRITICAL(&s_mux);
                session_reset_locked();
                portEXIT_CRITICAL(&s_mux);
                int nb = set_nonblock(c);
                ESP_LOGI(TAG, "remote: new client fd=%d nonblock=%d", c, nb);  /* temp diagnostic */
                if (nb < 0) { close(c); continue; }
                int one = 1;
                setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
                s_client = c;
                s_state_us = esp_timer_get_time();
                char hello[96];
                int hl = pt_hello_json(hello, sizeof hello, CONFIG_POCKET_TANK_REMOTE_PORT);
                if (hl < 0) { close_client("hello-err"); continue; }
                size_t hw = 0;
                int hrc = stage_frame(&s_pend_ctrl, RT_HELLO, (const uint8_t *)hello, (uint16_t)hl, &hw);
                ESP_LOGI(TAG, "remote: hello stage res=%d w=%u", hrc, (unsigned)hw);  /* temp diagnostic */
                if (hrc != SEND_OK) { close_client("hello-err"); continue; }
                /* Flush the HELLO immediately; if the buffer is full it stays
                 * pending and resumes on the next writable round. */
                int fr = pend_flush(&s_pend_ctrl, s_client);
                ESP_LOGI(TAG, "remote: hello flush=%d", fr);  /* temp diagnostic */
                if (fr < 0) { close_client("hello-err"); continue; }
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

        /* Frame atomicity: if a frame is half-written (off>0) on either slot,
         * finish only that one before touching the other slot; a control frame
         * must never splice into a snapshot half-frame. Control wins only when
         * choosing the next frame to start. */
        pend_t *active = pend_inflight(&s_pend_ctrl) ? &s_pend_ctrl
                       : pend_inflight(&s_pend)       ? &s_pend    : NULL;
        if (active) {
            int fr = pend_flush(active, s_client);
            if (fr == -1) { close_client("tx-error"); continue; }
            if (fr == -2) {
                ESP_LOGW(TAG, "remote: tx-abort half-frame type=%u fd=%d",
                         active->buf[0], s_client);
                pend_abort(active);
            }
        }

        if (!drain_tx()) continue;
        if (s_client < 0) continue;
        /* Drain a back-to-back snapshot burst this round: the mailbox is
         * latest-wins, so an offer posted between two sends rides the next
         * slot without waiting a full select round. Cap at three so a slow
         * peer cannot starve control. */
        for (int snap_round = 0; snap_round < 3 && s_client >= 0; snap_round++) {
            if (!drain_snapshot()) break;
        }

        /* Nothing in flight: start the next frame, control first. */
        if (!pend_inflight(&s_pend_ctrl) && !pend_inflight(&s_pend)) {
            pend_t *next = s_pend_ctrl.on ? &s_pend_ctrl : s_pend.on ? &s_pend : NULL;
            if (next) {
                int fr = pend_flush(next, s_client);
                if (fr == -1) { close_client("tx-error"); continue; }
                if (fr == -2) {
                    ESP_LOGW(TAG, "remote: tx-abort half-frame type=%u fd=%d",
                             next->buf[0], s_client);
                    pend_abort(next);
                }
            }
        }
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
    s_pend.buf = heap_caps_malloc(PEND_CAP, MALLOC_CAP_SPIRAM);
    if (!s_pend.buf) s_pend.buf = malloc(PEND_CAP);
    s_pend_ctrl.buf = heap_caps_malloc(PEND_CTRL_CAP, MALLOC_CAP_SPIRAM);
    if (!s_pend_ctrl.buf) s_pend_ctrl.buf = malloc(PEND_CTRL_CAP);
    for (int i = 0; i < REMOTE_TXQ_SLOTS; i++) {
        s_tx_bufs[i] = heap_caps_malloc(TX_CAP, MALLOC_CAP_SPIRAM);
        if (!s_tx_bufs[i]) s_tx_bufs[i] = malloc(TX_CAP);
    }
    remote_txq_init(&s_txq, s_tx_bufs, REMOTE_TXQ_SLOTS, TX_CAP);
    bool tx_ok = true;
    for (int i = 0; i < REMOTE_TXQ_SLOTS; i++) if (!s_tx_bufs[i]) tx_ok = false;
    if (!s_snap[0] || !s_snap[1] || !s_snap_tx || !s_pend.buf || !s_pend_ctrl.buf || !tx_ok) {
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
