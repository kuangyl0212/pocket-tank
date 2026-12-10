/* brain_cmd.h - the `brain token` console parser (Task 3).
 *
 * One raw console line in, one BRAIN| reply line out, over the existing
 * console/out abstraction. Pure and host-testable: the store is injected as a
 * callback, so no NVS/ESP-IDF code lives here.
 *
 * Accepted line: `brain token <64hex> [name]`
 *   - invalid token -> BRAIN|err|bad-token\n, consumed (true)
 *   - invalid name  -> BRAIN|err|bad-name\n, consumed (true); the store is
 *                      untouched - no half-provisioned board
 *   - store callback false -> BRAIN|err|nvs\n, consumed (true)
 *   - store true -> BRAIN|ok|token-set\n (no name) or
 *                    BRAIN|ok|token-set|<name>\n, consumed (true)
 *   - any other line -> false, no reply emitted
 *
 * On the success path the token is stored first, then the name (empty name
 * clears it). Neither value is ever logged by this module.
 */
#ifndef POCKET_TANK_BRAIN_CMD_H
#define POCKET_TANK_BRAIN_CMD_H

#include <stdbool.h>

/* One reply line. `ctx` is whatever the caller passed through. */
typedef void (*brain_cmd_out_fn)(const char *line, void *ctx);

/* Handle one raw console line. Returns true when this parser owns the line
 * (a `brain token ...` command); false leaves it for the director's other
 * branches. Reply lines go to `out`. The store callback receives `key`
 * "token"/"name" and the NUL-terminated payload (empty for a name clear);
 * return true when it persisted. */
bool brain_cmd_handle(const char *line, bool (*store_set)(const char *key, const char *value),
                      brain_cmd_out_fn out, void *ctx);

#endif
