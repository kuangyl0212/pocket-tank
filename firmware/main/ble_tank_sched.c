/* ble_tank_sched.c — see ble_tank_sched.h. Pure C: no IDF timer, no lock. */
#include "ble_tank_sched.h"

bool ble_tank_sched_due(ble_tank_clock_t *c, uint32_t now_ms, uint32_t period_ms) {
    if (!c->started) {
        c->last_ms = now_ms;
        c->started = true;
        return true;
    }
    /* unsigned difference: a u32 ms rollover between ticks still measures the
     * real elapsed gap, so the clock survives the 49.7-day wrap. */
    if (now_ms - c->last_ms >= period_ms) {
        c->last_ms = now_ms;
        return true;
    }
    return false;
}
