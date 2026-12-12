/* ble_tank.c — the companion app's TANK characteristic (Task 3; ble_tank.h).
 *
 * Threading: the offer and the poll both run on the tank task. The encoded
 * frame slot lives in ble_tank_frame.c; this transport only drains those bytes
 * into chunked BLE notifies. The live tank_t itself never crosses this boundary:
 * main.c offers a snapshot under the tank loop.
 *
 * Stall policy (fix round 3): a chunk that the controller mbuf can't accept
 * yet is retried on a time budget, not a fixed try count. The staged frame
 * resumes from the failed chunk on the next poll instead of restarting from
 * seq 0; a frame that blows its whole-frame budget is dropped once and the
 * next offer overwrites. First-chunk rejection (typically no subscription)
 * throttles its WARN to one line per few seconds.
 */
#include "ble_tank.h"

#include <stddef.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_att.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"

#include "ble_tank_frame.h"
#include "tank_snapshot.h"

/* THE WIRE ABI (2026-12-09): the snapshot is a raw tank_t, shared with the
 * 64-bit Android renderer. These pins make any pointer-width regression a
 * firmware build error instead of fish drawn at the top of the glass. */
_Static_assert(sizeof(fish_t) == 440, "fish_t wire size");
_Static_assert(sizeof(tank_t) == 7600, "tank_t wire size");
_Static_assert(offsetof(fish_t, model_idx) == 8, "fish_t.model_idx offset");
_Static_assert(offsetof(fish_t, x) == 16, "fish_t.x offset");
_Static_assert(offsetof(fish_t, y) == 20, "fish_t.y offset");
_Static_assert(offsetof(fish_t, heading) == 24, "fish_t.heading offset");

#define TANK_NOTIFY_PERIOD_MS 250u   /* 4 Hz raw tank_t; the phone interpolates to 60 fps */
#define TANK_STAT_WINDOW_MS 30000u  /* one ok/drop tally per 30 s on the serial log */
#define CHUNK_RETRY_BUDGET_MS 15u   /* per-chunk wait before this chunk is given up */
#define FRAME_BUDGET_MS       33u   /* whole-frame LEAD: never hold a staged frame this long */
#define PAYLOAD_SAFE_BYTES     182   /* conservative BLE 4.2 notify payload (packet < 190 B) */
#define FIRST_FAIL_WARN_MS     5000u /* first-chunk (unsubscribed) WARN throttle */

static const char *TAG = "tank";

static ble_tank_frame_t s_frame;  /* the shared encoded frame (Task 8) */

static uint32_t s_ok_frames;       /* frames notified in this stat window */
static uint32_t s_drop_frames;     /* frames dropped in this stat window */
static uint32_t s_stat_last_ms;    /* 0 = no window stamped yet */
static uint32_t s_first_fail_warn_ms;

/* A frame half-sent: resumed from s_tx_seq on the next poll. PSRAM when
 * present, else internal RAM; no static 4108 B buffer in internal BSS. */
static uint8_t *s_tx_frame;
static size_t   s_tx_len;
static uint16_t s_tx_seq;
static bool     s_tx_have;
static int64_t  s_tx_deadline_us;

/* Provision the frame slot and the staged send buffer once (PSRAM, internal
 * fallback). Returns false if neither pool could hold the frame buffer. */
static bool ensure_frame(void) {
    if (!s_frame.data && !ble_tank_frame_alloc(&s_frame)) return false;
    if (!s_tx_frame) {
        s_tx_frame = heap_caps_malloc(TANK_SNAPSHOT_FRAME_CAP, MALLOC_CAP_SPIRAM);
        if (!s_tx_frame) s_tx_frame = malloc(TANK_SNAPSHOT_FRAME_CAP);
    }
    return s_tx_frame != NULL;
}

static uint8_t s_chunk[TANK_CHUNK_HEAD + TANK_CHUNK_PAYLOAD_MAX];

static void chunk_put_le16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

/* Notify errors worth retrying: the controller/mbuf is momentarily busy or
 * out of memory. Anything else (not connected, bad state, too big) is fatal
 * for this chunk and the staged frame is dropped. */
static bool chunk_retryable(int rc) {
    switch (rc) {
    case BLE_HS_EAGAIN:
    case BLE_HS_EALREADY:
    case BLE_HS_ENOMEM:
    case BLE_HS_EBUSY:
    case BLE_HS_ECONTROLLER:
    case BLE_HS_ESTALLED:
    case BLE_HS_EPREEMPTED:
        return true;
    default:
        return false;
    }
}

/* One wire chunk: 0x54 0x4B, id/seq/total u16 LE, then <= payload bytes.
 * The mbuf is consumed either way; a fresh one is allocated each retry.
 * Retry runs until the chunk deadline (chunk budget, capped by the frame
 * budget) expires; returns false when the chunk could not be accepted. */
static bool send_chunk(uint16_t conn, uint16_t handle, uint16_t seq, uint16_t total,
                       const uint8_t *payload, int pay_len, int64_t chunk_deadline_us) {
    if (conn == BLE_HS_CONN_HANDLE_NONE) return false;
    chunk_put_le16(s_chunk + 2, TANK_CHUNK_ID_BOARD);
    chunk_put_le16(s_chunk + 4, seq);
    chunk_put_le16(s_chunk + 6, total);
    s_chunk[0] = TANK_CHUNK_MAGIC0;
    s_chunk[1] = TANK_CHUNK_MAGIC1;
    memcpy(s_chunk + TANK_CHUNK_HEAD, payload, (size_t)pay_len);

    for (;;) {
        struct os_mbuf *om = ble_hs_mbuf_from_flat(s_chunk, TANK_CHUNK_HEAD + pay_len);
        if (om != NULL) {
            int rc = ble_gatts_notify_custom(conn, handle, om);
            if (rc == 0) return true;
            if (!chunk_retryable(rc)) return false;
        }
        if (esp_timer_get_time() >= chunk_deadline_us) return false;
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}

void ble_tank_offer(const tank_t *t) {
    if (!ensure_frame() || !ble_tank_frame_offer(&s_frame, t)) {
        s_drop_frames++;
        ESP_LOGW(TAG, "tank snapshot encode failed");
    }
}

uint32_t ble_tank_stat_ok_frames(void) { return s_ok_frames; }

/* per 30 s: tally the frames notified vs dropped, then clear the counters.
 * A stat line rides the serial console only; the app gets the frames. */
static void frame_stat_log(uint32_t now_ms) {
    if (s_stat_last_ms == 0) { s_stat_last_ms = now_ms; return; }
    uint32_t elapsed = now_ms - s_stat_last_ms;
    if (elapsed >= TANK_STAT_WINDOW_MS) {
        float secs = (float)elapsed / 1000.0f;
        ESP_LOGI(TAG, "%.1f/s ok=%u drop=%u",
                 (float)(s_ok_frames + s_drop_frames) / secs,
                 (unsigned int)s_ok_frames, (unsigned int)s_drop_frames);
        s_ok_frames = 0;
        s_drop_frames = 0;
        s_stat_last_ms = now_ms;
    }
}

static void warn_first_fail(uint32_t now_ms, int mtu) {
    if (s_first_fail_warn_ms != 0 && now_ms - s_first_fail_warn_ms < FIRST_FAIL_WARN_MS) return;
    s_first_fail_warn_ms = now_ms;
    ESP_LOGW(TAG, "tank snapshot: first chunk rejected (MTU %d); client subscribed?", mtu);
}

void ble_tank_poll(uint32_t now_ms, uint16_t conn, uint16_t chr_handle, bool subscribed) {
    if (!subscribed || conn == BLE_HS_CONN_HANDLE_NONE) return;
    if (!ensure_frame()) return;
    if (!ble_tank_frame_due(&s_frame, now_ms, TANK_NOTIFY_PERIOD_MS)) return;   /* 4 Hz throttle (wrap-safe) */

    int64_t now_us = esp_timer_get_time();

    /* A staged frame that blew its whole-frame budget: drop it, fresh offer next. */
    if (s_tx_have && now_us > s_tx_deadline_us) {
        s_tx_have = false;
        s_drop_frames++;
    }

    if (!s_tx_have) {
        size_t len = 0;
        if (!ble_tank_frame_take(&s_frame, s_tx_frame, TANK_SNAPSHOT_FRAME_CAP, &len)) return;
        s_tx_len = len;
        s_tx_seq = 0;
        s_tx_have = true;
        s_tx_deadline_us = now_us + (int64_t)FRAME_BUDGET_MS * 1000;
    }

    /* Payload size follows the negotiated ATT MTU: a notify carries at most
     * (mtu - 3) bytes on the wire, minus the 8-byte chunk header. Capped to the
     * conservative 182 B so chunks stay under ~190 B on this radio. */
    int mtu = (int)ble_att_mtu(conn);
    int wire = mtu > 3 ? mtu - 3 : 20;
    int payload = wire - TANK_CHUNK_HEAD;
    if (payload > PAYLOAD_SAFE_BYTES) payload = PAYLOAD_SAFE_BYTES;
    if (payload < 1) {
        warn_first_fail(now_ms, mtu);
        s_tx_have = false;
        s_drop_frames++;
        frame_stat_log(now_ms);
        return;
    }

    uint16_t total = (uint16_t)((s_tx_len + (size_t)payload - 1) / (size_t)payload);
    for (; s_tx_seq < total; s_tx_seq++) {
        size_t off = (size_t)s_tx_seq * (size_t)payload;
        int pay = (int)(s_tx_len - off);
        if (pay > payload) pay = payload;
        int64_t chunk_deadline = now_us + (int64_t)CHUNK_RETRY_BUDGET_MS * 1000;
        if (chunk_deadline > s_tx_deadline_us) chunk_deadline = s_tx_deadline_us;
        if (!send_chunk(conn, chr_handle, s_tx_seq, total, s_tx_frame + off, pay, chunk_deadline)) {
            if (s_tx_seq == 0) warn_first_fail(now_ms, mtu);
            /* staged at s_tx_seq: resume on the next poll, or the frame budget drops it. */
            frame_stat_log(now_ms);
            return;
        }
    }
    s_tx_have = false;
    s_ok_frames++;
    frame_stat_log(now_ms);
}
