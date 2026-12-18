/* net_llm.h — board-direct chat over the tank's own radio (Task 13c, R22 wire
 * contract, docs/chat-protocol.md).
 *
 * The tank answers a `chat <text>` turn from its own radio when the RAM gate
 * allows; otherwise it says so plainly. The blocking HTTP exchange runs on the
 * LLM worker task (8 KB stack, priority 4, core 1); the tank/director task
 * never waits on it. Replies drain through net_llm_poll() on the director poll.
 *
 * Verbs on the NUS CMD line:
 *   llm url <http-url> | llm key <key> | llm model <name> | llm show | chat <text>
 *
 * Replies on OUT (the App finds `CHAT|` anywhere in a teed line):
 *   CHAT|say|<chunk>     repeated; answer split at ~180 bytes on UTF-8 boundaries
 *   CHAT|cmd|<json>      terminal, the narrow command shape (see chat-protocol.md)
 *   CHAT|err|<reason>    terminal; reason ∈ low-memory|no-wifi|tls-budget|timeout|
 *                        bad-args|busy|http-<code>
 *   CHAT|done            terminal after one or more `say` chunks
 *
 * The API is platform-independent: the device binding (net_llm_esp.c, the
 * CONFIG_POCKET_TANK_WIFI build) fills the seam; the host gate installs a fake.
 * The no-radio stub (`PT_SM_WIFI=0`) / hosted build links net_llm_stub.c, which answers no-wifi /
 * bad-args and never references the radio or the HTTP client.
 */
#ifndef NET_LLM_H
#define NET_LLM_H

#include <stdbool.h>
#include <stddef.h>

#define NET_LLM_CHUNK_MAX   180     /* say payload bytes per CHAT|say| line */
#define NET_LLM_BODY_CAP    4096     /* response body read cap (plan: 4 KB)  */
#define NET_LLM_TIMEOUT_MS  15000    /* HTTP wait before `timeout`           */
#define NET_LLM_RAM_MIN     (20 * 1024)   /* G1: internal free floor       */

/* One reply line. `ctx` is whatever the caller passed through. */
typedef void (*net_llm_out_fn)(const char *line, void *ctx);

/* Platform seam. Every call returns at once except http_post's device side,
 * which runs on the LLM worker. The host gate fakes all of these. */
typedef struct {
    bool (*has_radio)(void);
    bool (*ip)(char *out, size_t cap);
    int  (*internal_free)(void);
    int  (*connect_state)(void);              /* NET_IDLE/NET_BUSY/NET_DONE/NET_FAILED (update.h) */
    bool (*join_saved)(void);                  /* start a saved-network join; false if none saved */
    void (*http_begin)(const char *url, const char *body);   /* async: device side on the worker */
    bool (*http_result)(int *status, char *resp, size_t cap); /* true once the exchange finished */
    bool (*store_get)(const char *key, char *out, size_t cap);
    bool (*store_set)(const char *key, const char *value);
} net_llm_seam_t;

/* Bind the platform seam. Called once from the director init in the radio
 * build; the host gate calls it with the fake seam. */
void net_llm_set_seam(const net_llm_seam_t *seam);

/* One raw console line. Owns `llm url|key|model|show` and `chat <text>`.
 * Returns true when it consumed the line; replies go to `out`. */
bool net_llm_handle(const char *line, net_llm_out_fn out, void *ctx);

/* Drain the in-flight turn. Call from the director poll every frame; the
 * tank/director task never blocks on the HTTP exchange. Safe with no turn. */
void net_llm_poll(net_llm_out_fn out, void *ctx);

/* UTF-8 codepoint-boundary splitter, exposed for the host gate. Calls `cb`
 * with each chunk (<= max bytes, never inside a codepoint); returns count. */
int net_llm_split_chunks(const char *src, size_t max,
                        void (*cb)(const char *chunk, size_t len, void *ctx), void *ctx);

#endif
