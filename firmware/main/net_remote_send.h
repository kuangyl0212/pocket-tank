/* net_remote_send.h — send outcome classification for the companion link.
 *
 * Plain C, no IDF deps; host-tested by firmware/host_test/net_remote_send_host.c.
 *
 * A wire frame is a 3-byte header + payload. After a send() failure the bytes
 * actually written (`w`) decide what the transport does:
 *   - SEND_DROP    : w == 0, nothing went out; the frame is safe to discard,
 *                    the stream stays aligned and the link is kept;
 *   - SEND_PARTIAL : 0 < w < frame, a half frame is already on the wire; the
 *                    peer can no longer resynchronize, so the link must be
 *                    closed (no partial frame may be left to misalign the next);
 *   - SEND_OK      : the whole frame made it onto the wire.
 */
#ifndef NET_REMOTE_SEND_H
#define NET_REMOTE_SEND_H

#include <stdint.h>
#include <stddef.h>

enum send_res { SEND_OK = 0, SEND_DROP = 1, SEND_PARTIAL = 2 };

#define REMOTE_FRAME_HDR 3

/* Classify a write against the frame it belonged to. `payload_len` is the
 * frame payload (excluding the 3-byte header); `w` is the bytes actually
 * written before the failure. */
static inline int send_outcome(size_t w, uint16_t payload_len) {
    size_t frame = (size_t)REMOTE_FRAME_HDR + payload_len;
    if (w == 0) return SEND_DROP;
    if (w < frame) return SEND_PARTIAL;
    return SEND_OK;
}

#endif
