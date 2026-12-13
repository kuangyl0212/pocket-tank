/* ble_line_host.c — host test for the BLE console line accumulator (Task A1).
 *   cc -O1 -std=c11 -o ble_line_host ble_line_host.c ../main/ble_line.c && ./ble_line_host
 * No IDF deps: the module under test is pure C (firmware/main/ble_line.c).
 */
#include <stdio.h>
#include <string.h>
#include "../main/ble_line.h"

static int fails;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n", (msg)); fails++; } } while (0)

/* feed "fe"/"ed 2 2"/"24\nx" -> pop "feed 2 224", then pop false ('x' stays buffered) */
static void test_partial_writes(void) {
    char out[128];
    ble_line_reset();
    ble_line_feed((const uint8_t *)"fe", 2);
    ble_line_feed((const uint8_t *)"ed 2 2", 6);
    ble_line_feed((const uint8_t *)"24\nx", 4);
    CHECK(ble_line_pop(out, sizeof out) && !strcmp(out, "feed 2 224"), "partial: first line is 'feed 2 224'");
    CHECK(!ble_line_pop(out, sizeof out), "partial: half line 'x' stays buffered");
}

/* "state\nids\n" in one write -> pop "state", pop "ids", then drained */
static void test_multi_in_one_write(void) {
    char out[128];
    ble_line_reset();
    ble_line_feed((const uint8_t *)"state\nids\n", 10);
    CHECK(ble_line_pop(out, sizeof out) && !strcmp(out, "state"), "multi: first line 'state'");
    CHECK(ble_line_pop(out, sizeof out) && !strcmp(out, "ids"), "multi: second line 'ids'");
    CHECK(!ble_line_pop(out, sizeof out), "multi: drained after both");
}

/* 300 'a' with no newline -> overflow flag; then "\nstate\n" -> flag take once, pop "state" works */
static void test_oversize(void) {
    char out[128];
    uint8_t big[300];
    memset(big, 'a', sizeof big);
    ble_line_reset();
    ble_line_feed(big, (int)sizeof big);
    CHECK(ble_line_overflow_take(), "oversize: overflow flag set");
    CHECK(!ble_line_overflow_take(), "oversize: flag clears on take");
    ble_line_feed((const uint8_t *)"\nstate\n", 7);
    CHECK(ble_line_pop(out, sizeof out) && !strcmp(out, "state"), "oversize: next complete line survives");
}

/* "state" with no newline -> pop false */
static void test_no_newline_stays(void) {
    char out[128];
    ble_line_reset();
    ble_line_feed((const uint8_t *)"state", 5);
    CHECK(!ble_line_pop(out, sizeof out), "no newline: stays buffered");
}

int main(void) {
    test_partial_writes();
    test_multi_in_one_write();
    test_oversize();
    test_no_newline_stays();
    if (fails) { printf("ble_line_host FAIL (%d)\n", fails); return 1; }
    printf("ble_line_host PASS\n");
    return 0;
}
