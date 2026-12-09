/* ble_tank.c — the companion app's TANK characteristic (Task 3; ble_tank.h).
 *
 * Threading: the offer and the poll both run on the tank task; the critical
 * section guards the one pending slot against any future caller on another
 * task. The poll copies the slot under the lock, then encodes from that copy
 * unlocked, so the lock protects the whole slot read. The live tank_t itself
 * never crosses this boundary: main.c offers a snapshot under the tank loop.
 */
#include "ble_tank.h"

#include <stddef.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_att.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"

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

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static tank_t s_slot;              /* the one pending snapshot (latest-wins) */
static tank_t s_snap;              /* drained copy, encoded outside the lock */
static bool s_have;

/* V2: header + one raw tank_t. Sized from the shared frame cap so the static
 * buffer can never be smaller than the encoder's capacity check. */
static uint8_t s_frame[TANK_SNAPSHOT_FRAME_CAP];
static uint8_t s_chunk[TANK_CHUNK_HEAD + TANK_CHUNK_PAYLOAD_MAX];

static void chunk_put_le16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

void ble_tank_offer(const tank_t *t) {
    portENTER_CRITICAL(&s_mux);
    memcpy(&s_slot, t, sizeof s_slot);
    s_have = true;
    portEXIT_CRITICAL(&s_mux);
}

/* One wire chunk: 0x54 0x4B, id/seq/total u16 LE, then <= payload bytes.
 * Returns true if the notify was accepted; the mbuf is consumed either way. */
static bool send_chunk(uint16_t conn, uint16_t handle, uint16_t seq, uint16_t total,
                       const uint8_t *payload, int pay_len) {
    if (conn == BLE_HS_CONN_HANDLE_NONE) return false;
    chunk_put_le16(s_chunk + 2, TANK_CHUNK_ID_BOARD);
    chunk_put_le16(s_chunk + 4, seq);
    chunk_put_le16(s_chunk + 6, total);
    s_chunk[0] = TANK_CHUNK_MAGIC0;
    s_chunk[1] = TANK_CHUNK_MAGIC1;
    memcpy(s_chunk + TANK_CHUNK_HEAD, payload, (size_t)pay_len);

    struct os_mbuf *om = NULL;
    /* NimBLE's mbuf pool can be transiently empty when a raw tank_t frame is
     * 32 back-to-back notifies: wait for the host task to release one instead
     * of dropping the whole snapshot at seq 8/32. */
    for (int tries = 0; tries < 8 && om == NULL; tries++) {
        om = ble_hs_mbuf_from_flat(s_chunk, TANK_CHUNK_HEAD + pay_len);
        if (om == NULL) vTaskDelay(pdMS_TO_TICKS(2));
    }
    if (!om) return false;
    return ble_gatts_notify_custom(conn, handle, om) == 0;
}

void ble_tank_poll(uint32_t now_ms, uint16_t conn, uint16_t chr_handle, bool subscribed) {
    static uint32_t last_ms;
    if (!subscribed || conn == BLE_HS_CONN_HANDLE_NONE) return;
    if (now_ms - last_ms < TANK_NOTIFY_PERIOD_MS) return;   /* 4 Hz throttle (wrap-safe) */

    /* Drain the one pending slot under the lock into a private copy; encode
     * from that copy unlocked. The critical section therefore protects every
     * read of the shared slot even if a future caller offers from another task. */
    bool have;
    portENTER_CRITICAL(&s_mux);
    have = s_have;
    if (have) memcpy(&s_snap, &s_slot, sizeof s_snap);
    portEXIT_CRITICAL(&s_mux);
    if (!have) return;
    last_ms = now_ms;

    size_t frame_len = tank_snapshot_encode(&s_snap, s_frame, sizeof s_frame);
    if (!frame_len) { ESP_LOGW("pocket-tank", "tank snapshot encode failed"); return; }

    portENTER_CRITICAL(&s_mux);
    s_have = false;
    portEXIT_CRITICAL(&s_mux);

    /* Payload size follows the negotiated ATT MTU: a notify carries at most
     * (mtu - 3) bytes on the wire, minus the 8-byte chunk header. The 240 B
     * default holds on a good link; a smaller MTU just splits the frame more. */
    int mtu = (int)ble_att_mtu(conn);
    int wire = mtu > 3 ? mtu - 3 : 20;
    int payload = wire - TANK_CHUNK_HEAD;
    if (payload > TANK_CHUNK_PAYLOAD_MAX) payload = TANK_CHUNK_PAYLOAD_MAX;
    if (payload < 1) { ESP_LOGW("pocket-tank", "tank snapshot: MTU %d too small", mtu); return; }

    uint16_t total = (uint16_t)((frame_len + (size_t)payload - 1) / (size_t)payload);
    for (uint16_t seq = 0; seq < total; seq++) {
        size_t off = (size_t)seq * (size_t)payload;
        int pay = (int)(frame_len - off);
        if (pay > payload) pay = payload;
        if (!send_chunk(conn, chr_handle, seq, total, s_frame + off, pay)) {
            ESP_LOGW("pocket-tank", "tank snapshot notify failed at seq %u/%u", seq, total);
            return;   /* drop this frame: latest-wins, the next offer overwrites */
        }
    }
}
