/* net_remote_send_host.c — host test for the companion send outcome rules.
 *
 *   cc -O2 -std=c11 -I../main ../host_test/net_remote_send_host.c
 *
 * Plain C, no IDF deps. The wire frame is a 3-byte header + payload. After a
 * send() failure the bytes actually written (`w`) decide:
 *   - SEND_DROP    : w == 0, nothing on the wire -> discard the frame, keep
 *                    the connection (drop count +1, no close);
 *   - SEND_PARTIAL : half frame on the wire       -> stream unrecoverable,
 *                    close_client() exactly once (reason tx-partial);
 *   - SEND_OK      : the whole frame went out.
 *
 * The drain_tx / drain_snapshot / handle_frame call sites in net_remote.c map
 * SEND_PARTIAL to the single close and SEND_DROP to the counted drop; this
 * host test pins the classification those sites rely on.
 */
#include <assert.h>
#include <stdio.h>

#include "net_remote_send.h"

int main(void) {
    /* The 2.7 KB snapshot from the bench: payload 2879, header 3, frame 2882.
     * First 100 B written then EAGAIN -> half frame, close once. */
    assert(send_outcome(100, 2879) == SEND_PARTIAL);
    /* One byte short of the frame is still a half frame, not a clean write. */
    assert(send_outcome(2881, 2879) == SEND_PARTIAL);
    /* The whole frame on the wire -> OK. */
    assert(send_outcome(2882, 2879) == SEND_OK);
    assert(send_outcome(4000, 2879) == SEND_OK);

    /* Nothing went out -> safe drop, connection retained, drop +1. */
    assert(send_outcome(0, 2879) == SEND_DROP);

    /* A zero-length frame (PONG): header only. */
    assert(send_outcome(0, 0) == SEND_DROP);
    assert(send_outcome(1, 0) == SEND_PARTIAL);
    assert(send_outcome(REMOTE_FRAME_HDR, 0) == SEND_OK);

    /* Short reply line (the 91 B payload that still failed on the phone side). */
    assert(send_outcome(0, 91) == SEND_DROP);
    assert(send_outcome(50, 91) == SEND_PARTIAL);
    assert(send_outcome(94, 91) == SEND_OK);

    printf("net-remote-send: drop/partial/ok classification all passed\n");
    return 0;
}
