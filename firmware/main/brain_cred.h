/* brain_cred.h - per-device cloud-brain credential store (Task 4).
 *
 * The token (64 lowercase hex) and the optional device name live in NVS
 * namespace "brain", keys "token" / "name". The parser in common/brain_cmd.c
 * (Task 5 wiring) calls the setters; the cloud brain worker (net_brain.c) reads
 * them for the /decide headers.
 *
 * Privacy: neither value is ever logged, copied into a reply line, or put in
 * a report. A missing or corrupt token means "no token": the tank falls back
 * to the local rules; it never falls back to a hard-coded key.
 */
#ifndef BRAIN_CRED_H
#define BRAIN_CRED_H

#include "brain_token.h"
#include <stdbool.h>

/* Read the stored token. It is re-validated with brain_token_valid on every
 * read; returns false (out left untouched) when it is absent, corrupt, or
 * the wrong length. */
bool brain_cred_get(char out[BRAIN_TOKEN_LEN + 1]);

/* Validate with brain_token_normalize and persist the normalized token; an
 * invalid token is never written. True when it was stored. */
bool brain_cred_set(const char *token);

/* Persist the optional name; a NULL/empty name erases the stored name key
 * (no empty string is written). A non-empty name that fails brain_name_valid
 * is refused and the store is untouched. True when persisted or erased. */
bool brain_cred_set_name(const char *name);

/* Read the stored optional name; false when absent or empty. */
bool brain_cred_name(char out[BRAIN_NAME_LEN + 1]);

/* Erase both the token and the name keys. True when the store accepted it. */
bool brain_cred_clear(void);

/* True when a valid token is stored: the only gate that decides whether the
 * cloud brain may be contacted at all. */
bool brain_cred_has(void);

/* Format the device id: six Wi-Fi STA MAC bytes as 12 lowercase hex
 * characters, no colons, NUL-terminated (writes exactly 13 bytes). */
void brain_cred_device_id(char out[13]);

#endif
