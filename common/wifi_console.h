/* wifi_console.h - the S3's own Wi-Fi radio, brought up on demand, over the
 * BLE console (Task 13a, R20 wire contract).
 *
 * This is the console's thin translation layer: one raw NUS CMD line in, one
 * ASCII reply line out, over the existing net_port abstraction (update.h). It
 * is platform-independent so the plain-gcc host gate can run it beside the sim
 * port, exactly like ui_state.c for Task 6. The director keeps the single
 * command entry point; this module owns only the `wifi` verbs.
 *
 * Verbs (R20):
 *   wifi scan                       -> WIFI|scan|<ssid>|<rssi>|<open|wpa> per AP,
 *                                      then WIFI|scan|done|0 (R21 terminator)
 *   wifi set ssid=<ssid> pass=<pass>-> stores the network (R21: raw parse, no
 *                                      space tokenizing; SSID untrimmed, pass the
 *                                      remainder verbatim)
 *   wifi join                       -> WIFI|join|connecting, then
 *                                      WIFI|connected|<ip> or WIFI|fail|<reason>
 *   wifi status                     -> WIFI|status|ip|<ip>, then WIFI|net|<ssid>
 *                                      per saved network (never a password)
 *   wifi off                        -> starts a one-shot off job on the net
 *                                      worker; WIFI|off lands once the teardown
 *                                      has actually run, WIFI|fail|<reason> if it
 *                                      refuses. A second off while one is in
 *                                      flight answers WIFI|fail|timeout (retry
 *                                      later, not a link expiry). The handle
 *                                      returns at once: the tank task never waits
 *                                      on teardown.
 *
 * Replies ride the existing tee/OUT path: the firmware side hands each line to
 * the BLE OUT sink; the host test captures it in a buffer. The App parser finds
 * `WIFI|` anywhere in a tee line, so lines are emitted as-is, never prefixed.
 *
 * A build without the radio answers WIFI|fail|no-radio to every verb instead
 * of staying silent - the phone otherwise looks hung.
 */
#ifndef POCKET_TANK_WIFI_CONSOLE_H
#define POCKET_TANK_WIFI_CONSOLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* One reply line. `ctx` is whatever the caller passed through. */
typedef void (*wifi_console_out_fn)(const char *line, void *ctx);

/* Handle one raw console line. Returns true when the line is a `wifi` verb this
 * console owns (consumed); false leaves it for the director's other branches
 * (e.g. `wifi forget`, a bare `wifi` list). Reply lines go to `out`. */
bool wifi_console_handle(const char *line, wifi_console_out_fn out, void *ctx);

/* Drain the in-flight scan/join job. Call from the director poll every frame;
 * emits any follow-up lines (scan rows + terminator, connected/fail, the RAM
 * gate figures). Safe to call when no job is in flight. */
void wifi_console_poll(wifi_console_out_fn out, void *ctx);

/* The RAM gate measured after a successful join (Task 14). True when internal
 * free RAM stayed at or above the 20 KB floor; false means the later board-side
 * LLM must stay unavailable. Only meaningful after a join. */
bool wifi_console_ram_ok(void);

/* Take the pending post-join clock-sync result (seconds, esp_timer reading).
 * Returns true once per join, filling the outputs, and clears the pending flag;
 * false when no sync result is pending (the seam said no answer, or it was
 * already handed over). The firmware side applies it through the boot rebase. */
bool wifi_console_take_clock_sync(int64_t *unix_out, int64_t *at_us);

/* Map a NET_ERR_* code to the R20 fail-reason token (exposed for the host gate). */
const char *wifi_console_reason(int err);

#endif
