/* ble_line.h — BLE console line accumulator (Task A1).
 * Arbitrary BLE write chunking in (partial lines, two lines in one packet),
 * complete lines out. Pure C, no IDF deps; host-tested by
 * firmware/host_test/ble_line_host.c. NOT thread-safe by itself: the caller
 * (ble_bridge) guards feed/pop with a portMUX if tasks differ.
 */
#ifndef BLE_LINE_H
#define BLE_LINE_H

#include <stdbool.h>
#include <stdint.h>

void ble_line_reset(void);                      /* drop everything (BLE disconnect) */
void ble_line_feed(const uint8_t *data, int n); /* append arbitrary chunking; '\n'/'\r' end a line */
bool ble_line_pop(char *out, int cap);          /* next complete line (NUL-terminated) or false; half lines stay */
bool ble_line_overflow_take(void);              /* a line exceeded the buffer and was dropped; reads and clears */

#endif
