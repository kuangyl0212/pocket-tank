/* ble_tank.c — the companion app's TANK characteristic (Task 3; ble_tank.h).
 *
 * Threading: the offer and the poll both run on the tank task; the critical
 * section guards the one pending slot against any future caller on another
 * task. The NimBLE notify itself goes through the handle the bridge registered.
 */
#include "ble_tank.h"

#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"

#include "tank_snapshot.h"

#define TANK_NOTIFY_PERIOD_MS (1000u / 15u)   /* 15 Hz */

/* mz_compressBound(raw): raw + raw/4096 + raw/16384 + 11 — mirrored here so the
 * static frame buffer is sized without calling miniz at startup. */
#define TANK_ZLIB_BOUND(raw) ((raw) + ((raw) >> 12) + ((raw) >> 14) + 11u)
#define TANK_FRAME_CAP (TANK_SNAPSHOT_HEAD + TANK_ZLIB_BOUND(sizeof(tank_t)))

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static tank_t s_slot;              /* the one pending snapshot (latest-wins) */
static bool s_have;

static uint8_t s_frame[TANK_FRAME_CAP];
static uint8_t s_chunk[TANK_CHUNK_HEAD + TANK_CHUNK_PAYLOAD_MAX];

static void chunk_put_le16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

void ble_tank_offer(const tank_t *t) {
    portENTER_CRITICAL(&s_mux);
    memcpy(&s_slot, t, sizeof s_slot);
    s_have = true;
    portEXIT_CRITICAL(&s_mux);
}

/* One wire chunk: 0x54 0x4B, id/seq/total u16 LE, then <= 240 B payload. */
static void send_chunk(uint16_t conn, uint16_t handle, uint16_t seq, uint16_t total,
                       const uint8_t *payload, int pay_len) {
    if (conn == BLE_HS_CONN_HANDLE_NONE) return;
    chunk_put_le16(s_chunk + 2, TANK_CHUNK_ID_BOARD);
    chunk_put_le16(s_chunk + 4, seq);
    chunk_put_le16(s_chunk + 6, total);
    s_chunk[0] = TANK_CHUNK_MAGIC0;
    s_chunk[1] = TANK_CHUNK_MAGIC1;
    memcpy(s_chunk + TANK_CHUNK_HEAD, payload, (size_t)pay_len);

    struct os_mbuf *om = ble_hs_mbuf_from_flat(s_chunk, TANK_CHUNK_HEAD + pay_len);
    if (!om) return;
    ble_gatts_notify_custom(conn, handle, om);
}

void ble_tank_poll(uint32_t now_ms, uint16_t conn, uint16_t chr_handle, bool subscribed) {
    static uint32_t last_ms;
    if (!subscribed || conn == BLE_HS_CONN_HANDLE_NONE) return;
    if (now_ms - last_ms < TANK_NOTIFY_PERIOD_MS) return;   /* 15 Hz throttle (wrap-safe) */

    /* Drain the one pending slot. Both offer and poll run on the tank task; the
     * lock only guards the flag against a future cross-task caller. Encode from
     * the static slot so no tank_t copy lands on the (12 KB) tank stack. */
    const tank_t *snap;
    portENTER_CRITICAL(&s_mux);
    snap = s_have ? &s_slot : NULL;
    portEXIT_CRITICAL(&s_mux);
    if (!snap) return;
    last_ms = now_ms;

    size_t frame_len = tank_snapshot_encode(snap, s_frame, sizeof s_frame);
    if (!frame_len) { ESP_LOGW("pocket-tank", "tank snapshot encode failed"); return; }

    portENTER_CRITICAL(&s_mux);
    s_have = false;
    portEXIT_CRITICAL(&s_mux);

    uint16_t total = (uint16_t)((frame_len + TANK_CHUNK_PAYLOAD_MAX - 1) / TANK_CHUNK_PAYLOAD_MAX);
    for (uint16_t seq = 0; seq < total; seq++) {
        size_t off = (size_t)seq * TANK_CHUNK_PAYLOAD_MAX;
        int pay = (int)(frame_len - off);
        if (pay > TANK_CHUNK_PAYLOAD_MAX) pay = TANK_CHUNK_PAYLOAD_MAX;
        send_chunk(conn, chr_handle, seq, total, s_frame + off, pay);
    }
}
