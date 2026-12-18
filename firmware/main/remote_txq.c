/* remote_txq.c — the reply-line TX ring (see remote_txq.h). Pure C. */
#include "remote_txq.h"
#include <string.h>

void remote_txq_init(remote_txq_t *q, char *const *bufs, int n, int cap) {
    memset(q, 0, sizeof *q);
    if (n > REMOTE_TXQ_SLOTS) n = REMOTE_TXQ_SLOTS;
    if (n < 0) n = 0;
    q->cap = cap;
    for (int i = 0; i < n; i++) q->buf[i] = bufs[i];
}

void remote_txq_push(remote_txq_t *q, const char *line, int n) {
    if (!line || n <= 0 || q->cap <= 1) return;
    int len = n;
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) len--;
    if (len <= 0) return;
    int slots = 0;
    while (slots < REMOTE_TXQ_SLOTS && q->buf[slots]) slots++;
    if (slots == 0) return;
    if (q->count == slots) {                      /* drop oldest */
        q->head = (q->head + 1) % slots;
        q->count--;
        q->drops++;
    }
    int slot = (q->head + q->count) % slots;
    int copy = len < q->cap - 1 ? len : q->cap - 1;
    memcpy(q->buf[slot], line, (size_t)copy);
    q->buf[slot][copy] = '\0';
    q->len[slot] = copy;
    q->count++;
}

bool remote_txq_take(remote_txq_t *q, bool slot_free, const char **line, int *len) {
    if (q->count == 0 || !slot_free) return false;   /* busy slot: keep the line queued */
    int slot = q->head;
    q->head = (q->head + 1) % REMOTE_TXQ_SLOTS;
    q->count--;
    if (line) *line = q->buf[slot];
    if (len) *len = q->len[slot];
    return true;
}

int remote_txq_count(const remote_txq_t *q) { return q->count; }