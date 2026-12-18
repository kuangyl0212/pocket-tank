/* remote_txq_host.c — host test for the Wi-Fi reply-line ring (net_remote.c).
 *
 *   cc -O2 -std=c11 -I../main ../host_test/remote_txq_host.c ../main/remote_txq.c
 *
 * relay one tank poll can push a command reply, the 1 Hz STAT and the 1 Hz
 * EVT ui (the frame that carries the App's setup page) in the same tick; the
 * remote task stages one line per round and may find the control slot still
 * busy (socket EAGAIN). No queued line may be lost while the slot drains.
 */
#include <stdio.h>
#include <string.h>
#include "remote_txq.h"

static int fails;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s\n", m); fails++; } } while (0)

static char sbuf[REMOTE_TXQ_SLOTS][256];

static void reset(remote_txq_t *q) {
    char *ptrs[REMOTE_TXQ_SLOTS];
    for (int i = 0; i < REMOTE_TXQ_SLOTS; i++) ptrs[i] = sbuf[i];
    remote_txq_init(q, ptrs, REMOTE_TXQ_SLOTS, 256);
}

int main(void) {
    remote_txq_t q;
    const char *line = NULL;
    int len = 0;

    /* ---- one tick pushes reply + STAT + EVT ui (ble_bridge_poll order) ---- */
    const char *ui = "EVT|{\"t\":\"ui\",\"sel\":-1,\"tool\":0,\"modal\":\"\",\"pill\":0,\"lock\":0,\"night\":0,\"setup\":[0,0,0,0,0,0,0,0]}";
    const char *rep = "UI|setup|{\"pending\":true,\"active\":false,\"page\":-1}";
    reset(&q);
    remote_txq_push(&q, rep, (int)strlen(rep));
    remote_txq_push(&q, "STAT|{\"f\":2}", 13);
    remote_txq_push(&q, ui, (int)strlen(ui));
    CHECK(remote_txq_count(&q) == 3, "tick: three lines queued");

    CHECK(remote_txq_take(&q, true, &line, &len) && len == (int)strlen(rep) && !strncmp(line, rep, len),
          "tick: the reply goes out first");
    /* the socket had no room: the pending slot stays busy for two rounds */
    CHECK(!remote_txq_take(&q, false, &line, &len), "tick: busy slot stages nothing");
    CHECK(!remote_txq_take(&q, false, &line, &len), "tick: still nothing");
    CHECK(remote_txq_count(&q) == 2, "tick: the busy slot must not consume the queued lines");
    /* slot free again: STAT, then the EVT ui frame */
    CHECK(remote_txq_take(&q, true, &line, &len) && len == 13 && !strncmp(line, "STAT|", 5), "tick: STAT next");
    CHECK(remote_txq_take(&q, true, &line, &len) && len == (int)strlen(ui) && !strncmp(line, "EVT|", 4),
          "tick: EVT ui last, not lost");
    CHECK(remote_txq_count(&q) == 0, "tick: empty after the burst");
    CHECK(q.drops == 0, "tick: zero drops");
    CHECK(!remote_txq_take(&q, true, &line, &len), "empty: take returns false");

    /* ---- FIFO across a wrap-around ---- */
    reset(&q);
    for (int i = 0; i < REMOTE_TXQ_SLOTS; i++) { char b[16]; snprintf(b, sizeof b, "L%d", i); remote_txq_push(&q, b, (int)strlen(b)); }
    for (int r = 0; r < 4; r++) { CHECK(remote_txq_take(&q, true, &line, &len), "wrap: take"); }
    for (int i = 4; i < REMOTE_TXQ_SLOTS; i++) { char b[16]; snprintf(b, sizeof b, "L%d", i); remote_txq_push(&q, b, (int)strlen(b)); }
    for (int i = 4; i < REMOTE_TXQ_SLOTS; i++) {
        char b[16]; snprintf(b, sizeof b, "L%d", i);
        CHECK(remote_txq_take(&q, true, &line, &len) && len == (int)strlen(b) && !strncmp(line, b, len), "wrap: FIFO order");
    }
    CHECK(q.drops == 0, "wrap: no drops");

    /* ---- full ring: the ninth line evicts the oldest (drop-oldest) ---- */
    reset(&q);
    for (int i = 0; i < REMOTE_TXQ_SLOTS; i++) { char b[16]; snprintf(b, sizeof b, "L%d", i); remote_txq_push(&q, b, (int)strlen(b)); }
    remote_txq_push(&q, "L8", 2);
    CHECK(remote_txq_count(&q) == REMOTE_TXQ_SLOTS, "full: stays at the slot count");
    CHECK(q.drops == 1, "full: the ninth line evicts the oldest");
    CHECK(remote_txq_take(&q, true, &line, &len) && len == 2 && !strncmp(line, "L1", 2), "full: L0 is gone, L1 is first");

    /* ---- push normalisation: trailing CR/LF stripped, empty ignored, long truncated ---- */
    reset(&q);
    remote_txq_push(&q, "hello\r\n", 7);
    remote_txq_push(&q, "\n", 1);
    CHECK(remote_txq_count(&q) == 1, "push: empty line ignored");
    CHECK(remote_txq_take(&q, true, &line, &len) && len == 5 && !strncmp(line, "hello", 5), "push: trailing newline stripped");
    reset(&q);
    remote_txq_push(&q, &sbuf[0][0], 0);            /* zero length: ignored */
    CHECK(remote_txq_count(&q) == 0, "push: zero length ignored");
    /* over-long line is cut to cap - 1 and still NUL terminated in the slot */
    static char big[400];
    memset(big, 'x', sizeof big);
    char *one = big;
    char *ptrs2[1] = { sbuf[0] };
    remote_txq_init(&q, ptrs2, 1, 64);
    remote_txq_push(&q, one, (int)sizeof big);
    CHECK(remote_txq_take(&q, true, &line, &len) && len == 63, "push: truncated to cap - 1");
    CHECK(sbuf[0][63] == '\0', "push: slot stays NUL terminated");

    if (fails) { printf("remote-txq: %d check(s) FAILED\n", fails); return 1; }
    printf("remote-txq: all checks passed\n");
    return 0;
}