/* tank_frame_host.c — host test for the shared frame abstraction (Task 8).
 *
 *   cc -O2 -std=c11 -DTANK_240SQ=1 -I. -I../common -I../firmware/main \
 *      ../firmware/host_test/tank_frame_host.c ../firmware/main/ble_tank_frame.c \
 *      ../common/tank_snapshot.c -o build/tank-frame-test
 *
 * Plain C, no IDF deps: the frame slot encodes once at offer, every transport
 * takes the same bytes, and the 4 Hz throttle rides the same wrap-safe clock.
 */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "tank_snapshot.h"
#include "ble_tank_frame.h"

int main(void) {
    static tank_t t;
    memset(&t, 0, sizeof t);

    ble_tank_frame_t f;
    assert(ble_tank_frame_alloc(&f));
    ble_tank_frame_reset(&f);

    uint8_t buf[TANK_SNAPSHOT_FRAME_CAP];
    size_t len = 0;

    assert(!ble_tank_frame_take(&f, buf, sizeof buf, &len));   /* nothing offered */

    assert(ble_tank_frame_offer(&f, &t));
    assert(ble_tank_frame_take(&f, buf, sizeof buf, &len));
    assert(len > TANK_SNAPSHOT_HEAD && len <= TANK_SNAPSHOT_FRAME_CAP);
    assert(!ble_tank_frame_take(&f, buf, sizeof buf, &len));   /* drained, one frame */

    assert(ble_tank_frame_offer(&f, &t));
    assert(ble_tank_frame_take(&f, buf, sizeof buf, &len));
    assert(ble_tank_frame_due(&f, 1000, 250));                  /* 4 Hz throttle */
    assert(!ble_tank_frame_due(&f, 1100, 250));

    printf("tank-frame: ok\n");
    return 0;
}
