/* board_identity.h — the name this image answers to, in one place.
 *
 * Two wire-level spots carry the maker's name and must never disagree:
 *   - the BLE GAP device name (ble_bridge.c) the phone scans for. The app's
 *     TankUuids.DEVICE_NAME must equal it, or a name-only scan misses the board;
 *   - the Wi-Fi HELLO frame's "name" field (net_remote.c), informational, but
 *     it is what a serial log / packet capture shows as "this is the board".
 * sdkconfig.supermini's CONFIG_BT_NIMBLE_SVC_GAP_DEVICE_NAME is the same word
 * as the compile-time default; ble_bridge.c overrides it at runtime.
 *
 * Renaming the board is one edit here plus the matching Android label and
 * scan name. Pure C, no IDF deps: board_identity_host.c pins it from the host.
 */
#ifndef BOARD_IDENTITY_H
#define BOARD_IDENTITY_H

#include <stdio.h>

/** The board's advertised name: BLE GAP + Wi-Fi HELLO "name". */
#define PT_COMPANION_NAME "CyberTank"

static inline const char *pt_companion_name(void) { return PT_COMPANION_NAME; }

/** HELLO frame body: `{"v":1,"name":"<board>","port":<port>}`.
 *  Returns the bytes written (no NUL), or -1 when cap cannot hold the whole
 *  body — a truncated HELLO must never go on the wire. */
static inline int pt_hello_json(char *buf, size_t cap, int port) {
    int n = snprintf(buf, cap, "{\"v\":1,\"name\":\"%s\",\"port\":%d}",
                     PT_COMPANION_NAME, port);
    if (n < 0 || (size_t)n >= cap) return -1;
    return n;
}

#endif /* BOARD_IDENTITY_H */
