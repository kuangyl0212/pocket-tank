/* brain_cmd.h - the `brain` console parser (Task 3 token provisioning, Task 2
 * status report).
 *
 * One raw console line in, one BRAIN| reply line out, over the existing
 * console/out abstraction. Pure and host-testable: the store and the board
 * status are injected as callbacks, so no NVS/ESP-IDF/net_brain/tank code
 * lives here.
 *
 * Accepted lines:
 *   `brain status` -> BRAIN|status|token=<0|1>|ok=<n>|fail=<n>|http=<n>|
 *                     goal=<name|->|ms=<n|-1>|age=<n|-1>\n. The status callback
 *                     fills the fields; a NULL callback answers the all-zero /
 *                     -1 reply (no token, nothing requested yet). The goal name
 *                     is mapped by the director from the goal id, so this module
 *                     only carries the injected name string.
 *   `brain token <64hex> [name]`
 *   - invalid token -> BRAIN|err|bad-token\n, consumed (true)
 *   - invalid name  -> BRAIN|err|bad-name\n, consumed (true); the store is
 *                      untouched - no half-provisioned board
 *   - store callback false -> BRAIN|err|nvs\n, consumed (true)
 *   - store true -> BRAIN|ok|token-set\n (no name) or
 *                    BRAIN|ok|token-set|<name>\n, consumed (true)
 *   - any other line -> false, no reply emitted
 *
 * On the token success path the token is stored first, then the name (empty
 * name clears it). Neither value is ever logged by this module.
 */
#ifndef POCKET_TANK_BRAIN_CMD_H
#define POCKET_TANK_BRAIN_CMD_H

#include <stdbool.h>
#include "brain_token.h"

/* Content bytes of the longest legal `brain token` line: the command prefix
 * "brain token " (12) + BRAIN_TOKEN_LEN (64) + one separating space +
 * BRAIN_NAME_LEN (32). The serial accumulator is sized past this with slack;
 * the host gate asserts the longest line never overflows it. */
#define BRAIN_CMD_LINE_MAX  (12 + BRAIN_TOKEN_LEN + 1 + BRAIN_NAME_LEN)

/* One reply line. `ctx` is whatever the caller passed through. */
typedef void (*brain_cmd_out_fn)(const char *line, void *ctx);

/* Board-side snapshot injected for `brain status`. `goal` NULL renders as `-`;
 * `ms` / `age_s` -1 means no request has ever been made. */
typedef struct {
    bool have_token;
    unsigned ok, fail;
    int http;                 /* 0 = never requested; -1 = transport failure; else HTTP code */
    const char *goal;         /* goal name already mapped by the director; NULL -> `-` */
    int ms, age_s;
} brain_status_t;

/* Callback that fills a status snapshot. May be NULL: the reply then uses the
 * all-zero / -1 defaults. */
typedef void (*brain_status_fn)(brain_status_t *out);

/* Handle one raw console line. Returns true when this parser owns the line
 * (a `brain status` / `brain token ...` command); false leaves it for the
 * director's other branches. Reply lines go to `out`. The store callback
 * receives `key` "token"/"name" and the NUL-terminated payload (empty for a
 * name clear); return true when it persisted. */
bool brain_cmd_handle(const char *line, bool (*store_set)(const char *key, const char *value),
                      brain_status_fn status_get, brain_cmd_out_fn out, void *ctx);

#endif
