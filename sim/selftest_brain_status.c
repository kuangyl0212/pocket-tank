/* selftest_brain_status.c - host gate for Task 2: the pure `brain status`
 * console reply. Plain gcc, no SDL, no ESP-IDF: brain_cmd.c beside a fake
 * status callback and a fake out sink.
 *
 * Cases:
 *  A. Token + last result on board: the exact BRAIN|status line byte for byte,
 *     and the token plaintext never rides the reply.
 *  B. Never requested (no token, no /decide yet): goal=- ms=-1 age=-1, http=0.
 *  C. Edge spaces accepted; `brain statusx` is not owned and gets no reply.
 *  D. A NULL status callback falls back to the all-zero / -1 reply.
 *  E. Regression: `brain token <64hex>` still answers BRAIN|ok|token-set.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdbool.h>

#include "brain_token.h"
#include "brain_cmd.h"

#define CANARY       "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"

static char g_reply[128];
static brain_status_t g_st;
static int g_st_called;

static void fake_reset(void) {
    g_reply[0] = '\0';
    g_st_called = 0;
    memset(&g_st, 0, sizeof g_st);
    g_st.http = 0; g_st.ms = -1; g_st.age_s = -1;   /* match the parser's own defaults */
}

static void fake_status(brain_status_t *out) {
    g_st_called++;
    *out = g_st;
}

static bool fake_store(const char *k, const char *v) { (void)k; (void)v; return true; }

static void fake_out(const char *line, void *ctx) {
    (void)ctx;
    snprintf(g_reply, sizeof g_reply, "%s", line);
}

int main(void) {
    /* ---------- A. token + last result ---------- */
    fake_reset();
    g_st.have_token = true;
    g_st.ok = 12; g_st.fail = 1; g_st.http = 200;
    g_st.goal = "explore"; g_st.ms = 1430; g_st.age_s = 3;
    assert(brain_cmd_handle("brain status", fake_store, fake_status, fake_out, NULL));
    assert(g_st_called == 1);
    assert(strcmp(g_reply, "BRAIN|status|token=1|ok=12|fail=1|http=200|goal=explore|ms=1430|age=3\n") == 0);
    assert(!strstr(g_reply, CANARY));                 /* the token never rides the reply line */

    /* ---------- B. never requested ---------- */
    fake_reset();
    g_st.have_token = false;
    g_st.ok = 0; g_st.fail = 0; g_st.http = 0;
    g_st.goal = NULL; g_st.ms = -1; g_st.age_s = -1;
    assert(brain_cmd_handle("brain status", fake_store, fake_status, fake_out, NULL));
    assert(strcmp(g_reply, "BRAIN|status|token=0|ok=0|fail=0|http=0|goal=-|ms=-1|age=-1\n") == 0);

    /* ---------- C. edge spaces; statusx not owned ---------- */
    fake_reset();
    assert(brain_cmd_handle("  brain status  ", fake_store, fake_status, fake_out, NULL));
    assert(strcmp(g_reply, "BRAIN|status|token=0|ok=0|fail=0|http=0|goal=-|ms=-1|age=-1\n") == 0);

    fake_reset();
    assert(!brain_cmd_handle("brain statusx", fake_store, fake_status, fake_out, NULL));
    assert(g_reply[0] == '\0');
    assert(g_st_called == 0);

    /* ---------- D. NULL status callback: all-zero / -1 reply ---------- */
    fake_reset();
    assert(brain_cmd_handle("brain status", fake_store, NULL, fake_out, NULL));
    assert(strcmp(g_reply, "BRAIN|status|token=0|ok=0|fail=0|http=0|goal=-|ms=-1|age=-1\n") == 0);

    /* ---------- E. regression: `brain token` keeps its reply ---------- */
    fake_reset();
    assert(brain_cmd_handle("brain token " CANARY, fake_store, fake_status, fake_out, NULL));
    assert(strcmp(g_reply, "BRAIN|ok|token-set\n") == 0);
    assert(!strstr(g_reply, CANARY));

    printf("brain-status-test: ok\n");
    return 0;
}
