/* remote_ring.c — remote companion console line ring (Task 11; semantics pinned
 * by the plan). Complete lines queue in a ring of slots (the TCP transport may
 * deliver several commands in one chunk, faster than the tank task pops). '\n'
 * and '\r' both end a line and consecutive newlines count as one; a line past
 * REMOTE_LINE_CAP bytes is dropped and raises the overflow flag (the rest of that
 * line is swallowed to the newline). A full ring drops the OLDEST pending line
 * and raises overflow, matching the reply queue's policy.
 */
#include "remote_ring.h"

#include <string.h>

void remote_lines_init(remote_lines_t *r) {
    r->head = 0;
    r->count = 0;
    r->alen = 0;
    r->overflow = false;
    r->discarding = false;
}

/* Queue the current accumulator as one complete line; drop-oldest when full. */
static void push_line(remote_lines_t *r) {
    if (r->count == REMOTE_LINE_SLOTS) {
        r->head = (r->head + 1) % REMOTE_LINE_SLOTS;   /* drop oldest */
        r->count--;
        r->overflow = true;
    }
    int s = (r->head + r->count) % REMOTE_LINE_SLOTS;
    memcpy(r->slots[s], r->acc, (size_t)r->alen);
    r->slots[s][r->alen] = '\0';
    r->slen[s] = r->alen;
    r->count++;
    r->alen = 0;
}

void remote_lines_feed(remote_lines_t *r, const uint8_t *data, int n) {
    for (int i = 0; i < n; i++) {
        char ch = (char)data[i];
        if (ch == '\n' || ch == '\r') {
            if (r->discarding) {
                r->discarding = false;   /* the dropped line ends here, silently */
                r->alen = 0;
            } else if (r->alen > 0) {
                push_line(r);
            }                       /* consecutive newlines count as one */
        } else if (r->discarding) {
            /* still inside the over-long line: swallow */
        } else if (r->alen < REMOTE_LINE_CAP) {
            r->acc[r->alen++] = ch;
        } else {
            r->overflow = true;
            r->discarding = true;
            r->alen = 0;
        }
    }
}

/* Flush a partial line at the end of a framed message: a LINE frame is one
 * command even when the client omits the trailing newline. The accumulator's
 * remainder is queued as a complete line; an empty (or discarded) line is
 * dropped silently. Call after remote_lines_feed for each frame. */
void remote_lines_flush(remote_lines_t *r) {
    if (r->discarding) {
        r->discarding = false;
        r->alen = 0;
        return;
    }
    if (r->alen > 0) push_line(r);
}

bool remote_lines_pop(remote_lines_t *r, char *out, int cap) {
    if (r->count == 0)
        return false;
    int s = r->head % REMOTE_LINE_SLOTS;
    int take = r->slen[s] < cap - 1 ? r->slen[s] : cap - 1;
    memcpy(out, r->slots[s], (size_t)take);
    out[take] = '\0';
    r->head = (r->head + 1) % REMOTE_LINE_SLOTS;
    r->count--;
    return true;
}

bool remote_lines_overflow_take(remote_lines_t *r) {
    bool was = r->overflow;
    r->overflow = false;
    return was;
}
