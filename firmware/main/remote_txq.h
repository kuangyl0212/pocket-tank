/* remote_txq.h — the Wi-Fi companion link's reply-line TX ring (net_remote.c).
 *
 * one tank poll can push a burst of lines in the same tick: a command reply
 * (q_push), the 1 Hz STAT and the 1 Hz EVT ui (the frame that carries the App's
 * setup page). The remote task stages one line per round into the single
 * control pending slot; while that slot is still busy with a frame in flight
 * (socket EAGAIN) a queued line must stay queued — it is neither popped nor
 * counted as a drop.
 *
 * No locking here: net_remote.c guards every push/take with its own s_mux
 * critical section (the same one the old s_tx ring used).
 */
#ifndef REMOTE_TXQ_H
#define REMOTE_TXQ_H

#include <stdbool.h>

#define REMOTE_TXQ_SLOTS 8

typedef struct {
    char *buf[REMOTE_TXQ_SLOTS];
    int   len[REMOTE_TXQ_SLOTS];
    int   cap;
    int   head;
    int   count;
    int   drops;      /* lines evicted by a full ring (+ lines popped by a busy slot before the fix) */
} remote_txq_t;

/* Bind the queue to n caller-owned buffers of cap bytes each (n <= REMOTE_TXQ_SLOTS). */
void remote_txq_init(remote_txq_t *q, char *const *bufs, int n, int cap);
/* Append one line: trailing CR/LF stripped, empty ignored, long cut to cap - 1.
 * A full ring evicts its oldest line and counts the drop. */
void remote_txq_push(remote_txq_t *q, const char *line, int n);
/* Hand over the oldest line when the pending slot is free. Returns false when
 * the ring is empty or the slot is busy (the line then stays queued). */
bool remote_txq_take(remote_txq_t *q, bool slot_free, const char **line, int *len);
int  remote_txq_count(const remote_txq_t *q);

#endif