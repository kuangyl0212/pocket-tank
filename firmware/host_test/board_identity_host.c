/* board_identity_host.c — host test for the board's advertised name.
 *
 *   cc -O2 -std=c11 -Imain host_test/board_identity_host.c -o /tmp/board_identity_host
 *
 * Two things leave the board carrying this name and the phone has to agree
 * with both: the BLE GAP device name the app scans for (TankUuids.DEVICE_NAME)
 * and the Wi-Fi HELLO frame's "name" field. Renaming one side only turns into
 * "board advertises, app never finds it", so the wording is pinned here rather
 * than left to two literals in two objects.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "board_identity.h"

int main(void) {
    /* The name the app's scan string must equal. */
    assert(strcmp(pt_companion_name(), "CyberTank") == 0);

    /* The HELLO body net_remote.c stages on accept: v1, the same name, the port. */
    char buf[96];
    int n = pt_hello_json(buf, sizeof buf, 8266);
    assert(n > 0);
    assert((size_t)n == strlen(buf));
    assert(strstr(buf, "\"v\":1") != NULL);
    assert(strstr(buf, "\"name\":\"CyberTank\"") != NULL);
    assert(strstr(buf, "\"port\":8266") != NULL);

    /* A capture that cannot hold the whole body is refused, never truncated:
     * a half-written JSON would reach the app as a parse failure. */
    char tiny[8];
    assert(pt_hello_json(tiny, sizeof tiny, 8266) < 0);

    printf("board-identity: advertised name %s, HELLO json pinned\n", pt_companion_name());
    return 0;
}
