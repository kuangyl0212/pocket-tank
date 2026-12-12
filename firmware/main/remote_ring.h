/* remote_ring.h — remote companion console line accumulator (Task 11).
 *
 * The Wi-Fi TCP transport feeds complete lines here; the tank task drains
 * them through the same dispatch path the BLE console takes. Arbitrary chunk
 * framing in (partial lines, two lines in one packet), complete lines out.
 *
 * Plain C, no IDF deps; host-tested by firmware/host_test/remote_ring_host.c.
 * SPSC by design (remote task feeds, tank task pops): NOT thread-safe by
 * itself, the caller (net_remote.c) guards feed/pop with a portMUX if the
 * producer and consumer are different tasks.
 */
#ifndef REMOTE_RING_H
#define REMOTE_RING_H

#include <stdbool.h>
#include <stdint.h>

#define REMOTE_LINE_CAP  192   /* content bytes held for one line; past this the line drops */
#define REMOTE_LINE_SLOTS 8    /* complete lines waiting for pop; a fuller burst drops + flags */

typedef struct {
    char  slots[REMOTE_LINE_SLOTS][REMOTE_LINE_CAP];
    int   slen[REMOTE_LINE_SLOTS];
    int   head;            /* consumed index */
    int   count;           /* pending lines */
    char  acc[REMOTE_LINE_CAP];
    int   alen;
    bool  overflow;        /* a line was dropped for size (or the ring was full) */
    bool  discarding;      /* swallowing the rest of the over-long line */
} remote_lines_t;

void remote_lines_init(remote_lines_t *r);                       /* drop everything */
void remote_lines_feed(remote_lines_t *r, const uint8_t *data, int n);
void remote_lines_flush(remote_lines_t *r);                      /* flush a partial line after one framed message */
bool remote_lines_pop(remote_lines_t *r, char *out, int cap);     /* next complete line, NUL-terminated; half lines stay */
bool remote_lines_overflow_take(remote_lines_t *r);               /* read and clear the overflow flag */

#endif
