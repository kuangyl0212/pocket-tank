/* ble_line.c — BLE console line accumulator (Task A1; semantics pinned by the plan).
 * Complete lines queue up in a small ring of slots (BLE may deliver several
 * lines in one MTU, faster than the tank task pops). '\n' and '\r' both end a
 * line and consecutive newlines count as one; a line with no newline past 255
 * bytes is dropped and raises the overflow flag (the rest of that line is
 * swallowed to the newline); a full slot ring does the same.
 */
#include "ble_line.h"

#include <string.h>

#define BLE_LINE_CAP 255   /* content bytes held for one line; past this the line is dropped */
#define BLE_LINE_SLOTS 8   /* complete lines waiting for pop; a fuller burst drops + flags */

static char slots[BLE_LINE_SLOTS][BLE_LINE_CAP + 1];
static int slen[BLE_LINE_SLOTS];
static int sq, sr;         /* consumed index, received index; pending = sr - sq */

static char acc[BLE_LINE_CAP + 1];
static int alen;
static bool overflow;      /* a line was dropped for size (or the ring was full) */
static bool discarding;    /* swallowing the rest of the over-long line */

void ble_line_reset(void) {
    sq = sr = 0;
    alen = 0;
    overflow = false;
    discarding = false;
}

void ble_line_feed(const uint8_t *data, int n) {
    for (int i = 0; i < n; i++) {
        char ch = (char)data[i];
        if (ch == '\n' || ch == '\r') {
            if (discarding) {
                discarding = false;   /* the dropped line ends here, silently */
                alen = 0;
            } else if (alen > 0) {
                if (sr - sq < BLE_LINE_SLOTS) {
                    int s = sr % BLE_LINE_SLOTS;
                    memcpy(slots[s], acc, (size_t)alen);
                    slots[s][alen] = '\0';
                    slen[s] = alen;
                    sr++;
                } else {
                    overflow = true;  /* app is not draining fast enough: drop the newest */
                }
                alen = 0;
            }                       /* consecutive newlines count as one */
        } else if (discarding) {
            /* still inside the over-long line: swallow */
        } else if (alen < BLE_LINE_CAP) {
            acc[alen++] = ch;
        } else {
            overflow = true;
            discarding = true;
            alen = 0;
        }
    }
}

bool ble_line_pop(char *out, int cap) {
    if (sr == sq)
        return false;
    int s = sq % BLE_LINE_SLOTS;
    int take = slen[s] < cap - 1 ? slen[s] : cap - 1;
    memcpy(out, slots[s], (size_t)take);
    out[take] = '\0';
    sq++;
    return true;
}

bool ble_line_overflow_take(void) {
    bool was = overflow;
    overflow = false;
    return was;
}
