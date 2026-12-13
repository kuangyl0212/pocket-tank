/* selftest_brain_reply.c - host gate for the cloud /decide reply parser.
 * Plain gcc, no SDL, no ESP-IDF: brain_reply.c beside the tank goal enum.
 *
 * Cases:
 *  A. NULL / empty / whitespace body: refused as "empty reply" (distinct from
 *     a malformed JSON that parses far enough to name a field).
 *  B. Valid 4-field reply: accepted, id / urgency / confidence / runner_up
 *     pinned to the server's observed shape.
 *  C. goal 99: refused "goal out of range".
 *  D. urgency 9.5: refused "urgency out of range".
 *  E. goal key missing: read as -1, refused "goal out of range".
 */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdbool.h>

#include "brain_reply.h"

static void check_refused(const char *body, const char *want_reason) {
    goal_t out = { GOAL_COUNT, 0, 1.0f, GOAL_COUNT };
    const char *reason = NULL;
    bool ok = brain_reply_parse(body, &out, &reason);
    assert(!ok);
    assert(reason != NULL);
    assert(strcmp(reason, want_reason) == 0);
}

int main(void) {
    /* A. empty body cases */
    check_refused(NULL, "empty reply");
    check_refused("", "empty reply");
    check_refused("   ", "empty reply");

    /* B. valid reply: the server's observed shape for the replay state */
    {
        const char *body = "{\"goal\":0,\"urgency\":5.0,\"confidence\":0.86,\"runner_up\":2}";
        goal_t out = { GOAL_COUNT, 0, 0.0f, GOAL_COUNT };
        const char *reason = NULL;
        bool ok = brain_reply_parse(body, &out, &reason);
        assert(ok);
        assert(out.id == 0);
        assert(fabsf(out.urgency - 5.0f) < 1e-6f);
        assert(fabsf(out.confidence - 0.86f) < 1e-6f);
        assert(out.runner_up == 2);
    }

    /* C. goal out of range */
    check_refused("{\"goal\":99,\"urgency\":5.0,\"confidence\":0.86,\"runner_up\":2}",
                  "goal out of range");

    /* D. urgency out of range */
    check_refused("{\"goal\":0,\"urgency\":9.5,\"confidence\":0.86,\"runner_up\":2}",
                  "urgency out of range");

    /* E. missing goal key: read as -1 -> goal out of range */
    check_refused("{\"urgency\":5.0,\"confidence\":0.86,\"runner_up\":2}",
                  "goal out of range");

    printf("brain-reply-test: ok\n");
    return 0;
}
