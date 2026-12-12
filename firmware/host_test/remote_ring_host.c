/* remote_ring_host.c — host test for the remote console line ring (Task 11).
 *
 *   cc -O2 -std=c11 -I../main ../host_test/remote_ring_host.c ../main/remote_ring.c
 *
 * Plain C, no IDF deps: chunked input accumulates into complete '\n'-ended
 * lines; a trailing '\r' is stripped; over-long and overflowing lines drop
 * and set the overflow flag. The ring itself is SPSC: net_remote.c guards
 * feed/pop with its own portMUX if the producer and consumer are tasks.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "remote_ring.h"

int main(void) {
    remote_lines_t r;
    remote_lines_init(&r);
    char out[REMOTE_LINE_CAP];

    remote_lines_feed(&r, (const uint8_t *)"ui tap 1 2\n", (int)strlen("ui tap 1 2\n"));
    assert(remote_lines_pop(&r, out, sizeof out) && strcmp(out, "ui tap 1 2") == 0);
    assert(!remote_lines_pop(&r, out, sizeof out));

    remote_lines_feed(&r, (const uint8_t *)"ui drag 3 4\r\n", (int)strlen("ui drag 3 4\r\n"));
    assert(remote_lines_pop(&r, out, sizeof out) && strcmp(out, "ui drag 3 4") == 0);

    /* two lines in one chunk, a bare \r ends the second */
    const char *two = "ui light\nui startle 120 120\r";
    remote_lines_feed(&r, (const uint8_t *)two, (int)strlen(two));
    assert(remote_lines_pop(&r, out, sizeof out) && strcmp(out, "ui light") == 0);
    assert(remote_lines_pop(&r, out, sizeof out) && strcmp(out, "ui startle 120 120") == 0);
    assert(!remote_lines_pop(&r, out, sizeof out));

    /* an over-long line is dropped and raises the overflow flag; the rest of
     * that line is swallowed to the newline, the next line survives. */
    char longline[REMOTE_LINE_CAP + 16];
    memset(longline, 'x', sizeof longline - 1);
    longline[sizeof longline - 1] = '\0';
    remote_lines_feed(&r, (const uint8_t *)longline, (int)strlen(longline));
    remote_lines_feed(&r, (const uint8_t *)"\nui tap 9 9\n", (int)strlen("\nui tap 9 9\n"));
    assert(remote_lines_overflow_take(&r));
    assert(remote_lines_pop(&r, out, sizeof out) && strcmp(out, "ui tap 9 9") == 0);
    assert(!remote_lines_pop(&r, out, sizeof out));

    printf("remote-ring: ok\n");
    return 0;
}
