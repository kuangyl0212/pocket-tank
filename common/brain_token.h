/* brain_token.h - per-device cloud-brain token and optional device name, pure
 * validation/normalization (Task 3).
 *
 * Platform-independent so the plain-gcc host gate can run it beside the sim
 * port, exactly like wifi_console.h. No ESP-IDF headers here; the NVS store
 * (Task 4) and the BLE/console wiring (Task 5) consume these functions.
 *
 * A token is exactly 64 lowercase hex characters (32 random bytes). Input is
 * trimmed of ASCII spaces at both ends and case-folded A-F -> a-f before the
 * length/charset check; truncated or padded tokens are never accepted.
 *
 * A name is optional: empty means "clear the stored name"; otherwise 1-32
 * characters from [A-Za-z0-9 _.-]. The name is never an authentication
 * factor.
 */
#ifndef POCKET_TANK_BRAIN_TOKEN_H
#define POCKET_TANK_BRAIN_TOKEN_H

#include <stdbool.h>

#define BRAIN_TOKEN_LEN 64
#define BRAIN_NAME_LEN  32

/* True when `s` normalizes to exactly 64 lowercase hex characters. */
bool brain_token_valid(const char *s);

/* Trim ASCII spaces, fold A-F to a-f, validate, and write the normalized
 * 64-char NUL-terminated token to `out`. Returns false (out left untouched)
 * on an invalid or wrong-length token. */
bool brain_token_normalize(const char *in, char out[BRAIN_TOKEN_LEN + 1]);

/* True when the name is empty (clear) or 1-32 chars from the allowed set. */
bool brain_name_valid(const char *name);

#endif
