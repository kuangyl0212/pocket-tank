/* brain_cmd.c - see brain_cmd.h. The `brain token <64hex> [name]` console
 * parser: one raw line in, one BRAIN| reply line out. The store is injected
 * as a callback, so this module has no NVS/ESP-IDF dependency and allocates
 * nothing. */
#include "brain_cmd.h"
#include "brain_token.h"
#include <stdio.h>
#include <string.h>

static void say(brain_cmd_out_fn out, void *ctx, const char *line) {
    if (out && line) out(line, ctx);
}

bool brain_cmd_handle(const char *line, bool (*store_set)(const char *key, const char *value),
                      brain_status_fn status_get, brain_cmd_out_fn out, void *ctx) {
    if (!line || !store_set) return false;

    const char *p = line;
    while (*p == ' ') p++;
    if (strncmp(p, "brain", 5) != 0) return false;
    p += 5;
    while (*p == ' ') p++;

    /* `brain status`: a pure snapshot reply; the board state is injected by the
     * callback (NULL -> all-zero / -1 defaults). Checked before the token branch
     * so `brain token ...` keeps its exact original behaviour. */
    if (strncmp(p, "status", 6) == 0 && (p[6] == '\0' || p[6] == ' ')) {
        brain_status_t st;
        memset(&st, 0, sizeof st);
        st.ms = -1; st.age_s = -1;
        if (status_get) status_get(&st);
        const char *goal = st.goal ? st.goal : "-";
        char reply[128];
        snprintf(reply, sizeof reply,
                 "BRAIN|status|token=%u|ok=%u|fail=%u|http=%d|goal=%s|ms=%d|age=%d\n",
                 st.have_token ? 1u : 0u, st.ok, st.fail, st.http, goal, st.ms, st.age_s);
        say(out, ctx, reply);
        return true;
    }

    if (strncmp(p, "token", 5) != 0) return false;
    p += 5;
    if (*p != '\0' && *p != ' ') return false;      /* e.g. `braintokenx` */
    while (*p == ' ') p++;

    /* token field: the next run of non-space characters */
    const char *t0 = p;
    while (*p && *p != ' ') p++;
    size_t tlen = (size_t)(p - t0);
    if (tlen > BRAIN_TOKEN_LEN) {
        say(out, ctx, "BRAIN|err|bad-token\n");
        return true;
    }
    char raw_token[BRAIN_TOKEN_LEN + 1];
    memcpy(raw_token, t0, tlen);
    raw_token[tlen] = '\0';

    char token[BRAIN_TOKEN_LEN + 1];
    if (!brain_token_normalize(raw_token, token)) {
        say(out, ctx, "BRAIN|err|bad-token\n");
        return true;
    }

    /* name: the remainder after the token, edge-spaces and CR/LF trimmed */
    while (*p == ' ') p++;
    const char *q = p;
    while (*q && *q != '\r' && *q != '\n') q++;
    const char *qend = q;
    while (qend > p && qend[-1] == ' ') qend--;
    size_t nlen = (size_t)(qend - p);
    if (nlen > BRAIN_NAME_LEN) {
        say(out, ctx, "BRAIN|err|bad-name\n");
        return true;
    }
    char name[BRAIN_NAME_LEN + 1];
    memcpy(name, p, nlen);
    name[nlen] = '\0';

    if (!brain_name_valid(name)) {
        say(out, ctx, "BRAIN|err|bad-name\n");
        return true;
    }

    /* Both inputs validated before any write: a rejected name leaves the store
     * untouched (no half-provisioned board). On success token first, then the
     * name; an empty name clears the stored one. */
    if (!store_set("token", token)) {
        say(out, ctx, "BRAIN|err|nvs\n");
        return true;
    }
    if (!store_set("name", name)) {
        say(out, ctx, "BRAIN|err|nvs\n");
        return true;
    }

    if (name[0] == '\0') {
        say(out, ctx, "BRAIN|ok|token-set\n");
    } else {
        char reply[BRAIN_NAME_LEN + 32];
        snprintf(reply, sizeof reply, "BRAIN|ok|token-set|%s\n", name);
        say(out, ctx, reply);
    }
    return true;
}
