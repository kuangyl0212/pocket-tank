/* ble_tank_frame.h — one encoded tank_t frame, shared by every transport.
 *
 * The render task encodes the tank once at offer; the BLE transport (and later
 * the Wi-Fi mirror) drain the same bytes from this slot. No transport re-encodes
 * the tank, and a frame taken by one transport is gone: latest-wins on the next
 * offer. Pure C, no IDF timer or lock: offer and take run on the tank task.
 *
 * The 4108 B frame buffer lives in PSRAM when the board has it, falling back to
 * internal RAM; `ble_tank_frame_alloc` provisions it once at transport start.
 */
#ifndef BLE_TANK_FRAME_H
#define BLE_TANK_FRAME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ble_tank_sched.h"
#include "tank_snapshot.h"

typedef struct {
    uint8_t  *data;                          /* PSRAM when present, else internal; NULL before alloc */
    size_t   len;                            /* valid byte count in data */
    bool     have;                           /* a frame is pending in this slot */
    ble_tank_clock_t clk;                    /* the transport throttle (wrap-safe) */
} ble_tank_frame_t;

/* Allocate the frame buffer (PSRAM, internal fallback) and clear the slot.
 * Returns false if neither memory pool could hold TANK_SNAPSHOT_FRAME_CAP. */
bool ble_tank_frame_alloc(ble_tank_frame_t *f);

/* Clear the slot and the throttle clock (reset / new session). Keeps the buffer. */
void ble_tank_frame_reset(ble_tank_frame_t *f);

/* Encode `t` into the frame slot once (latest-wins). Returns false when the
 * encoder rejects the tank; the pending frame is left untouched in that case. */
bool ble_tank_frame_offer(ble_tank_frame_t *f, const tank_t *t);

/* Drain the current frame: copy the encoded bytes into `out` (out_cap must fit
 * the frame length), report the length in out_len, clear the have bit. Returns
 * false when no frame is pending or out_cap is too small. */
bool ble_tank_frame_take(ble_tank_frame_t *f, uint8_t *out, size_t out_cap, size_t *out_len);

/* Throttle: true when period_ms elapsed since the last due tick (or the first
 * call since reset). Advances the stamp on true; early calls leave it. */
bool ble_tank_frame_due(ble_tank_frame_t *f, uint32_t now_ms, uint32_t period_ms);

#endif
