/* ble_tank_sched.h — monotonic-ms frame clock for the companion TANK stream.
 *
 * One clock per transport (BLE, later the Wi-Fi mirror): a frame is due when
 * the unsigned gap since the last due tick reaches `period_ms`. The first
 * tick after reset is always due; the subtraction wraps safely around the
 * u32 millisecond rollover. The clock itself holds no timer and no lock: the
 * poll calls it on the tank task, exactly like the offer does.
 */
#ifndef BLE_TANK_SCHED_H
#define BLE_TANK_SCHED_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t last_ms;   /* stamp of the last tick that returned true */
    bool     started;
} ble_tank_clock_t;

/* True when `now_ms` is at least `period_ms` after the last due tick (or this
 * is the first call since reset); records the tick and advances the stamp.
 * An early call returns false without moving the stamp. */
bool ble_tank_sched_due(ble_tank_clock_t *c, uint32_t now_ms, uint32_t period_ms);

#endif
