/* selftest_brain_token.c - host gate for Task 3: the pure brain-token /
 * device-name validation and the `brain token` console parser.
 *
 * Plain gcc, no SDL, no ESP-IDF. A fake store captures what the parser would
 * persist; a fake out sink captures every reply line the way the firmware's
 * BLE OUT/tee path would.
 *
 * Cases:
 *  A. Token normalize/validate: trim spaces, fold A-F to lowercase, reject
 *     non-hex and any length other than exactly 64.
 *  B. Name validate: empty (clear) or 1-32 chars from [A-Za-z0-9 _.-].
 *  C. Command happy path: token + name stored, exact reply; token-only clears
 *     the name; the normalized lowercase token is what lands in the store.
 *  D. Reject paths: bad-name leaves the store untouched; bad-token likewise;
 *     a non-`brain token` line is returned false with no reply.
 *  E. Store failure: the callback returns false -> BRAIN|err|nvs, consumed.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdbool.h>

#include "brain_token.h"
#include "brain_cmd.h"
#include "director.h"

#define CANARY       "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
#define CANARY_UPPER "0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF"

static char out[BRAIN_TOKEN_LEN + 1];
static char g_saved_token[BRAIN_TOKEN_LEN + 1], g_saved_name[BRAIN_NAME_LEN + 1];
static char g_reply[96];
static int g_store_fail;   /* when non-zero, the fake store refuses every write */

static void fake_reset(void) {
    g_saved_token[0] = '\0';
    g_saved_name[0] = '\0';
    g_reply[0] = '\0';
    g_store_fail = 0;
}

static bool fake_set(const char *k, const char *v) {
    if (g_store_fail) return false;
    if (!strcmp(k, "token")) snprintf(g_saved_token, sizeof g_saved_token, "%s", v);
    else if (!strcmp(k, "name")) snprintf(g_saved_name, sizeof g_saved_name, "%s", v);
    return true;
}

static void fake_out(const char *line, void *ctx) {
    (void)ctx;
    snprintf(g_reply, sizeof g_reply, "%s", line);
}

int main(void) {
    /* ---------- A. token normalize / validate ---------- */
    assert(brain_token_normalize("  " CANARY_UPPER "  ", out) && strcmp(out, CANARY) == 0);
    assert(!brain_token_valid("abc"));
    assert(!brain_token_valid(CANARY "0"));          /* 65 hex: reject */
    assert(brain_token_valid(CANARY));
    assert(!brain_token_valid("  " CANARY_UPPER "g")); /* non-hex at 64 chars: reject */

    /* ---------- B. name validate ---------- */
    assert(brain_name_valid(""));
    assert(brain_name_valid("living-room"));
    assert(brain_name_valid("Bad Name_1.2-"));
    assert(!brain_name_valid("bad/name"));
    assert(!brain_name_valid("name-that-is-way-too-long-for-the-32-byte-limit"));

    /* ---------- C. command happy path: token + name ---------- */
    fake_reset();
    assert(brain_cmd_handle("brain token " CANARY " living-room", fake_set, NULL, fake_out, NULL));
    assert(strcmp(g_saved_token, CANARY) == 0);
    assert(strcmp(g_saved_name, "living-room") == 0);
    assert(strcmp(g_reply, "BRAIN|ok|token-set|living-room\n") == 0);
    assert(!strstr(g_reply, CANARY));                 /* the token never rides the reply line */

    /* token-only: the absent name clears the stored name. Pre-seed the old name
     * so the clear write is exercised: if the empty-name store_set were dropped,
     * this seeded value would survive and the assertion would fail. */
    fake_reset();
    snprintf(g_saved_name, sizeof g_saved_name, "%s", "living-room");
    assert(brain_cmd_handle("brain token " CANARY, fake_set, NULL, fake_out, NULL));
    assert(strcmp(g_reply, "BRAIN|ok|token-set\n") == 0);
    assert(strcmp(g_saved_name, "") == 0);

    /* uppercase + spaced token through the command path normalizes before store */
    fake_reset();
    assert(brain_cmd_handle("brain token  " CANARY_UPPER "  living-room", fake_set, NULL, fake_out, NULL));
    assert(strcmp(g_saved_token, CANARY) == 0);
    assert(strcmp(g_saved_name, "living-room") == 0);
    assert(strcmp(g_reply, "BRAIN|ok|token-set|living-room\n") == 0);

    /* ---------- D. reject paths: store stays untouched ---------- */
    fake_reset();
    assert(brain_cmd_handle("brain token " CANARY " bad/name", fake_set, NULL, fake_out, NULL));
    assert(strcmp(g_reply, "BRAIN|err|bad-name\n") == 0);
    assert(g_saved_token[0] == '\0' && g_saved_name[0] == '\0');

    fake_reset();
    assert(brain_cmd_handle("brain token abc", fake_set, NULL, fake_out, NULL));
    assert(strcmp(g_reply, "BRAIN|err|bad-token\n") == 0);
    assert(g_saved_token[0] == '\0' && g_saved_name[0] == '\0');

    fake_reset();
    assert(!brain_cmd_handle("wifi status", fake_set, NULL, fake_out, NULL));
    assert(g_reply[0] == '\0');

    /* ---------- E. store callback refuses -> nvs ---------- */
    fake_reset();
    g_store_fail = 1;
    assert(brain_cmd_handle("brain token " CANARY, fake_set, NULL, fake_out, NULL));
    assert(strcmp(g_reply, "BRAIN|err|nvs\n") == 0);

    /* ---------- F2: the longest legal line must fit the serial accumulator.
     * A 32-char valid name pads the line to BRAIN_CMD_LINE_MAX content bytes;
     * director.c's s_line is DIRECTOR_LINE_CAP elements (content + NUL). */
    {
        char longest[BRAIN_CMD_LINE_MAX + 1];
        const char pad[BRAIN_NAME_LEN + 1] =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZ012345";   /* 32 chars, valid name set */
        snprintf(longest, sizeof longest, "brain token %s %s", CANARY, pad);
        assert(strlen(longest) == BRAIN_CMD_LINE_MAX);
        assert(BRAIN_CMD_LINE_MAX + 1 <= DIRECTOR_LINE_CAP);
    }

    printf("brain-token-test: ok\n");
    return 0;
}
