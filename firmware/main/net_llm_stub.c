/* net_llm_stub.c — no-radio shipping build (CONFIG_POCKET_TANK_NO_RADIO / hosted).
 *
 * The chat verbs are recognized so the controller always gets a plain answer,
 * never silence and never a link into the radio/HTTP code. A recognized verb
 * answers CHAT|err|no-wifi; a malformed verb (empty `llm` subverb, empty
 * `chat` text) answers CHAT|err|bad-args.
 */
#include "net_llm.h"
#include <stdio.h>
#include <string.h>

void net_llm_set_seam(const net_llm_seam_t *seam) { (void)seam; }

static bool verb_match(const char *line, const char *v, int n) {
    return !strncmp(line, v, n) && (!line[n] || line[n] == ' ');
}

bool net_llm_handle(const char *line, net_llm_out_fn out, void *ctx) {
    if (!line) return false;
    bool llm = verb_match(line, "llm", 3);
    bool chat = verb_match(line, "chat", 4);
    if (!llm && !chat) return false;

    const char *p = llm ? line + 3 : line + 4;
    while (*p == ' ') p++;
    const char *reason = *p ? "no-wifi" : "bad-args";

    char buf[48];
    snprintf(buf, sizeof buf, "CHAT|err|%s", reason);
    if (out) out(buf, ctx);
    return true;
}

void net_llm_poll(net_llm_out_fn out, void *ctx) { (void)out; (void)ctx; }
