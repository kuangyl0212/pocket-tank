/* ble_tank.h — the companion app's TANK characteristic (Task 3).
 *
 * What crosses BLE is the tank STATE, never pixels. The live tank_t stays on
 * the tank loop: the offer/poll split below is what enforces that BLE never
 * touches the live tank_t. main.c calls ble_tank_offer under the tank loop to
 * copy a snapshot into the one-slot handoff (latest-wins, no unbounded
 * queue); ble_tank_poll drains that slot under the lock into a private copy,
 * encodes the PTK1 frame (common/tank_snapshot.h) and chunks it for the wire.
 * The poll never reads the live tank_t.
 *
 * Service 6e40000c-0000-1000-8000-00805f9b34fb, notify char 6e40000d-...,
 * frames at 15 Hz. Chunk layout: 0x54 0x4B | id u16 LE | seq u16 LE |
 * total u16 LE | payload (last <= 240 B; sized to the negotiated MTU).
 * Ruling R2: id is fixed to 0.
 */
#ifndef BLE_TANK_H
#define BLE_TANK_H

#include <stdbool.h>
#include <stdint.h>

#include "tank.h"

/* Tank task: copy `t` into the pending slot. A snapshot the poll has not
 * drained yet is overwritten (latest-wins). */
void ble_tank_offer(const tank_t *t);

/* Tank task, after the scene poll: at most 15 Hz, drain the pending slot and
 * notify the TANK characteristic. `conn` is the active connection handle,
 * `chr_handle` the registered notify handle, `subscribed` mirrors the app's
 * CCCD. No-op when there is no subscriber or no connection. */
void ble_tank_poll(uint32_t now_ms, uint16_t conn, uint16_t chr_handle, bool subscribed);

#endif
