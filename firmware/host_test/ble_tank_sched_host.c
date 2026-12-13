/* ble_tank_sched_host.c — host test for the BLE tank-frame throttle clock (Task 6).
 *   cc -O2 -std=c11 -I../main ../host_test/ble_tank_sched_host.c ../main/ble_tank_sched.c
 * No IDF deps: the due/period clock is pure C (firmware/main/ble_tank_sched.c).
 */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "ble_tank_sched.h"

int main(void) {
    ble_tank_clock_t c = {0};
    assert(ble_tank_sched_due(&c, 1000, 250));      /* first call */
    assert(!ble_tank_sched_due(&c, 1100, 250));     /* too early */
    assert(ble_tank_sched_due(&c, 1250, 250));      /* exact */
    c.last_ms = 0xFFFFFF00u; c.started = true;
    assert(ble_tank_sched_due(&c, 0x00000020u, 250)); /* wrap: 288 ms */
    printf("ble-tank-sched: ok\n");
    return 0;
}
