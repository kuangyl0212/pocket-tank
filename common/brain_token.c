/* brain_token.c - see brain_token.h. Pure token/name validation and token
 * normalization: no NVS, no ESP-IDF, no allocation. */
#include "brain_token.h"
#include <string.h>

/* Fold one hex character. Digits and lowercase a-f pass through; uppercase
 * A-F fold to lowercase; anything else is rejected. */
static bool hex_fold(char c, char *folded) {
    if (c >= '0' && c <= '9') { *folded = c; return true; }
    if (c >= 'a' && c <= 'f') { *folded = c; return true; }
    if (c >= 'A' && c <= 'F') { *folded = (char)(c - 'A' + 'a'); return true; }
    return false;
}

bool brain_token_normalize(const char *in, char out[BRAIN_TOKEN_LEN + 1]) {
    if (!in || !out) return false;
    const char *p = in;
    while (*p == ' ') p++;                          /* trim leading ASCII spaces */
    const char *end = p + strlen(p);
    while (end > p && end[-1] == ' ') end--;        /* trim trailing ASCII spaces */
    size_t n = (size_t)(end - p);
    if (n != BRAIN_TOKEN_LEN) return false;         /* truncated or padded: reject */
    for (size_t i = 0; i < n; i++) {
        char f;
        if (!hex_fold(p[i], &f)) return false;      /* non-hex: reject */
        out[i] = f;
    }
    out[BRAIN_TOKEN_LEN] = '\0';
    return true;
}

bool brain_token_valid(const char *s) {
    char tmp[BRAIN_TOKEN_LEN + 1];
    return brain_token_normalize(s, tmp);
}

bool brain_name_valid(const char *name) {
    if (!name) return false;
    size_t n = strlen(name);
    if (n == 0) return true;                         /* empty: clear the stored name */
    if (n > BRAIN_NAME_LEN) return false;
    for (size_t i = 0; i < n; i++) {
        char c = name[i];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == ' ' || c == '_' ||
                  c == '.' || c == '-';
        if (!ok) return false;
    }
    return true;
}
