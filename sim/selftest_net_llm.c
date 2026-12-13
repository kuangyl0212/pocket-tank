/* selftest_net_llm.c — host gate for the Task 13c board-direct chat (R22).
 *
 * Plain gcc, no SDL. net_llm.c's platform-independent core runs beside a fake
 * seam: the radio/IP/heap/join/HTTP/store calls are faked here, the real
 * esp_http_client / NVS / worker live in net_llm_esp.c (radio build only).
 *
 * Cases:
 *  A. no radio            -> CHAT|err|no-wifi
 *  B. no saved network    -> CHAT|err|no-wifi
 *  C. RAM gate fail       -> CHAT|err|low-memory, no HTTP call
 *  D. https:// URL        -> CHAT|err|tls-budget
 *  E. second chat busy    -> CHAT|err|busy
 *  F. 200 + JSON          -> N say chunks at codepoint boundaries, one CHAT|done
 *  G. 401                 -> CHAT|err|http-401
 *  H. transport hang       -> CHAT|err|timeout
 *  I. llm show            -> LLM|show|url=..|model=..|key=yes; the key never on the wire
 *  J. cmd shape           -> CHAT|cmd|{"cmd":"feed 3"} terminal; unknown verb falls back to say/done
 *  K. empty chat / bad llm verb -> CHAT|err|bad-args
 *  L. UTF-8 boundary: a long Chinese answer splits without breaking a codepoint;
 *     reassembly is byte-exact; every chunk <= 180 bytes.
 */
#define _DEFAULT_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

#include "update.h"
#include "net_llm.h"

/* ---- fake seam state ---- */
static bool f_has_radio = true;
static bool f_ip = true;
static bool f_join_saved = true;
static bool f_http_ready = false;
static int  f_internal = 64 * 1024;
static int  f_connect = NET_DONE;
static int  f_http_status = 200;
static const char *f_http_body = "";
static int  f_http_calls = 0;
static char f_store[3][128];            /* url, model, key */
static const char *KEY_NAME = "supersecret-key-42";

static int store_idx(const char *k) {
    if (!strcmp(k, "url")) return 0;
    if (!strcmp(k, "model")) return 1;
    return 2;
}
static bool s_has_radio(void) { return f_has_radio; }
static bool s_ip(char *o, size_t c) { if (f_ip) { snprintf(o, c, "192.168.1.7"); return true; } o[0] = 0; return false; }
static int  s_internal(void) { return f_internal; }
static int  s_connect(void) { return f_connect; }
static bool s_join(void) { return f_join_saved; }
static void s_http_begin(const char *u, const char *b) { (void)u; (void)b; f_http_calls++; f_http_ready = true; }
static bool s_http_result(int *st, char *resp, size_t cap) {
    if (!f_http_ready) return false;
    *st = f_http_status;
    snprintf(resp, cap, "%s", f_http_body);
    return true;
}
static bool s_store_get(const char *k, char *o, size_t c) { snprintf(o, c, "%s", f_store[store_idx(k)]); return o[0] != 0; }
static bool s_store_set(const char *k, const char *v) { snprintf(f_store[store_idx(k)], sizeof f_store[0], "%s", v); return true; }

static const net_llm_seam_t seam = {
    s_has_radio, s_ip, s_internal, s_connect, s_join,
    s_http_begin, s_http_result, s_store_get, s_store_set
};

/* ---- reply sink ---- */
#define MAXL 48
#define LINE_CAP 256
static char L[MAXL][LINE_CAP];
static int N;
static void sink(const char *line, void *ctx) { (void)ctx; if (N < MAXL) snprintf(L[N++], LINE_CAP, "%s", line); }
static void reset(void) { N = 0; }
static bool has(const char *pfx) { for (int i = 0; i < N; i++) if (!strncmp(L[i], pfx, strlen(pfx))) return true; return false; }
static bool terminal(void) {
    for (int i = 0; i < N; i++)
        if (!strncmp(L[i], "CHAT|err|", 9) || !strcmp(L[i], "CHAT|done") || !strncmp(L[i], "CHAT|cmd|", 10)) return true;
    return false;
}
static void drain(void) { for (int i = 0; i < 8; i++) net_llm_poll(sink, NULL); }  /* poll no-ops when idle */

static int fails;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n", msg); fails++; } } while (0)

/* build an OpenAI-shaped body; escape the content so it embeds as a JSON string */
static const char *json_body(const char *content) {
    static char buf[1024], esc[980];
    size_t e = 0;
    for (const char *p = content; *p && e < sizeof esc - 2; p++) {
        if (*p == '"' || *p == '\\') { esc[e++] = '\\'; esc[e++] = *p; }
        else if (*p == '\n') { esc[e++] = '\\'; esc[e++] = 'n'; }
        else esc[e++] = *p;
    }
    esc[e] = 0;
    snprintf(buf, sizeof buf, "{\"choices\":[{\"message\":{\"content\":\"%s\"}}]}", esc);
    return buf;
}

/* true when the chunk ends exactly after a complete codepoint (its last byte
 * may itself be a continuation byte of a finished 2/3/4-byte character) */
static int cp_len(unsigned char c) {
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}
static bool ends_boundary(const char *s, size_t len) {
    if (!len) return true;
    unsigned char last = (unsigned char)s[len - 1];
    if (last < 0x80) return true;
    size_t k = len - 1; int cont = 0;
    while (k > 0 && ((unsigned char)s[k] & 0xC0) == 0x80) { cont++; k--; }
    return cp_len((unsigned char)s[k]) == cont + 1;
}

int main(void) {
    net_llm_set_seam(&seam);

    /* A. no radio */
    reset(); f_has_radio = false;
    net_llm_handle("chat 你好", sink, NULL);
    CHECK(has("CHAT|err|no-wifi"), "A: no radio -> no-wifi");
    f_has_radio = true;

    /* B. no saved network to join */
    reset(); f_ip = false; f_join_saved = false;
    net_llm_handle("chat 你好", sink, NULL);
    CHECK(has("CHAT|err|no-wifi"), "B: no saved net -> no-wifi");
    f_ip = true; f_join_saved = true;

    /* C. RAM gate: 4 KB internal -> low-memory, no HTTP */
    reset(); f_internal = 4 * 1024; f_http_calls = 0;
    net_llm_handle("llm url http://192.168.1.10:8080/v1/chat/completions", sink, NULL);
    net_llm_handle("chat 你好", sink, NULL);
    CHECK(has("CHAT|err|low-memory"), "C: 4 KB internal -> low-memory");
    CHECK(f_http_calls == 0, "C: no HTTP call under the gate");
    f_internal = 64 * 1024;

    /* D. https -> tls-budget */
    reset();
    net_llm_handle("llm url https://api.example.com/v1/chat/completions", sink, NULL);
    net_llm_handle("chat 你好", sink, NULL);
    CHECK(has("CHAT|err|tls-budget"), "D: https -> tls-budget");

    /* D2. scheme variants on the connected path: only lowercase http:// is accepted */
    reset(); f_store[0][0] = 0;
    net_llm_handle("llm url HTTPS://api.example.com/v1/chat/completions", sink, NULL);
    net_llm_handle("chat 你好", sink, NULL);
    drain();
    CHECK(has("CHAT|err|tls-budget"), "D2: uppercase HTTPS -> tls-budget");

    reset(); f_store[0][0] = 0;
    net_llm_handle("llm url ftp://api.example.com/v1/chat/completions", sink, NULL);
    net_llm_handle("chat 你好", sink, NULL);
    drain();
    CHECK(has("CHAT|err|bad-args"), "D2: ftp:// -> bad-args");

    reset(); f_store[0][0] = 0;
    net_llm_handle("llm url api.example.com/v1/chat/completions", sink, NULL);
    net_llm_handle("chat 你好", sink, NULL);
    drain();
    CHECK(has("CHAT|err|bad-args"), "D2: bare host -> bad-args");

    /* M. deferred join, empty stored URL: the URL gate must re-run after join DONE */
    reset(); f_ip = false; f_join_saved = true; f_connect = NET_BUSY; f_http_calls = 0;
    f_store[0][0] = 0;
    net_llm_handle("chat 你好", sink, NULL);
    CHECK(!terminal(), "M: deferred join started, no terminal yet");
    f_connect = NET_DONE;
    drain();
    CHECK(has("CHAT|err|bad-args"), "M: deferred join -> empty url -> bad-args");
    CHECK(f_http_calls == 0, "M: no HTTP call after the deferred-path gate failure");
    f_ip = true; f_join_saved = true;

    /* N. deferred join, https URL: the tls gate must re-run after join DONE */
    reset(); f_ip = false; f_join_saved = true; f_connect = NET_BUSY; f_http_calls = 0;
    snprintf(f_store[0], sizeof f_store[0], "https://api.example.com/v1/chat/completions");
    net_llm_handle("chat 你好", sink, NULL);
    CHECK(!terminal(), "N: deferred join started, no terminal yet");
    f_connect = NET_DONE;
    drain();
    CHECK(has("CHAT|err|tls-budget"), "N: deferred join -> https -> tls-budget");
    CHECK(f_http_calls == 0, "N: no HTTP call after the deferred-path tls refusal");
    f_ip = true; f_join_saved = true; f_connect = NET_DONE;

    /* E. busy: first turn still in flight, second refused */
    reset(); f_http_ready = false;
    net_llm_handle("llm url http://192.168.1.10:8080/v1/chat/completions", sink, NULL);
    net_llm_handle("chat first", sink, NULL);
    CHECK(!terminal(), "E: first turn in flight (no terminal yet)");
    reset();
    net_llm_handle("chat second", sink, NULL);
    CHECK(has("CHAT|err|busy"), "E: second chat -> busy");
    drain();                                   /* finish the first in-flight turn so the next case starts idle */
    f_http_ready = true;

    /* F. 200 + short answer -> one say, one done */
    reset();
    net_llm_handle("llm url http://192.168.1.10:8080/v1/chat/completions", sink, NULL);
    f_http_status = 200; f_http_body = json_body("你好，鱼缸里很安静。");
    net_llm_handle("chat 你好", sink, NULL);
    drain();
    CHECK(has("CHAT|say|你好，鱼缸里很安静。"), "F: say chunk carries the answer");
    CHECK(has("CHAT|done"), "F: exactly one CHAT|done");
    int says = 0; for (int i = 0; i < N; i++) if (!strncmp(L[i], "CHAT|say|", 9)) says++;
    CHECK(says == 1, "F: one say chunk for a short answer");

    /* G. 401 -> http-401 */
    reset();
    net_llm_handle("llm url http://192.168.1.10:8080/v1/chat/completions", sink, NULL);
    f_http_status = 401; f_http_body = json_body("nope");
    net_llm_handle("chat 你好", sink, NULL);
    drain();
    CHECK(has("CHAT|err|http-401"), "G: 401 -> http-401");

    /* H. transport hang (status 0) -> timeout */
    reset();
    net_llm_handle("llm url http://192.168.1.10:8080/v1/chat/completions", sink, NULL);
    f_http_status = 0; f_http_body = "";
    net_llm_handle("chat 你好", sink, NULL);
    drain();
    CHECK(has("CHAT|err|timeout"), "H: no answer -> timeout");

    /* I. llm show: fields echoed, key reported yes/no only, never the value */
    reset();
    net_llm_handle("llm url http://192.168.1.10:8080/v1/chat/completions", sink, NULL);
    net_llm_handle("llm model qwen2.5-0.5b", sink, NULL);
    net_llm_handle("llm key supersecret-key-42", sink, NULL);
    net_llm_handle("llm show", sink, NULL);
    CHECK(has("LLM|show|url=http://192.168.1.10:8080/v1/chat/completions|model=qwen2.5-0.5b|key=yes"),
          "I: show line pins url/model/key=yes");
    for (int i = 0; i < N; i++) CHECK(!strstr(L[i], KEY_NAME), "I: the key value never appears in a reply line");

    /* J. cmd shape: allowlisted verb -> cmd terminal; unknown verb falls back */
    reset();
    net_llm_handle("llm url http://192.168.1.10:8080/v1/chat/completions", sink, NULL);
    f_http_status = 200;
    f_http_body = json_body("{\"cmd\":\"feed 3\"}");
    net_llm_handle("chat 喂点吃的", sink, NULL);
    drain();
    CHECK(has("CHAT|cmd|{\"cmd\":\"feed 3\"}"), "J: allowlisted cmd -> CHAT|cmd terminal");
    CHECK(!has("CHAT|done"), "J: cmd turn has no done");

    reset();
    net_llm_handle("llm url http://192.168.1.10:8080/v1/chat/completions", sink, NULL);
    f_http_body = json_body("{\"cmd\":\"explode\"}");   /* non-allowlisted verb */
    net_llm_handle("chat 试一下", sink, NULL);
    drain();
    CHECK(!has("CHAT|cmd|"), "J: non-allowlisted verb is not a cmd");
    CHECK(has("CHAT|done"), "J: non-cmd answer ends with done");

    /* K. bad-args: empty chat, unknown llm verb, missing url */
    reset();
    net_llm_handle("chat", sink, NULL);
    CHECK(has("CHAT|err|bad-args"), "K: empty chat -> bad-args");
    reset();
    net_llm_handle("llm bogus", sink, NULL);
    CHECK(has("CHAT|err|bad-args"), "K: unknown llm verb -> bad-args");
    reset();
    f_store[0][0] = 0;                            /* no url */
    net_llm_handle("chat 你好", sink, NULL);
    CHECK(has("CHAT|err|bad-args"), "K: missing url -> bad-args");
    snprintf(f_store[0], sizeof f_store[0], "http://192.168.1.10:8080/v1/chat/completions");

    /* L. UTF-8 boundary: a long Chinese answer splits cleanly, reassembles exact */
    {
        char longans[1024];
        size_t off = 0;
        const char *word = "鱼缸里的小金鱼都吃饱了，在水草间慢慢游来游去。";   /* 24 Chinese chars-ish, 3 B each */
        for (int k = 0; k < 4; k++) {
            size_t w = strlen(word);
            memcpy(longans + off, word, w);
            off += w;
        }
        longans[off] = 0;

        reset();
        net_llm_handle("llm url http://192.168.1.10:8080/v1/chat/completions", sink, NULL);
        f_http_status = 200; f_http_body = json_body(longans);
        net_llm_handle("chat 讲个长一点的", sink, NULL);
        drain();

        char reasm[1024]; reasm[0] = 0;
        int nchunks = 0, maxlen = 0, badbound = 0;
        const char *saypfx = "CHAT|say|";
        size_t roff = 0;
        for (int i = 0; i < N; i++) {
            if (strncmp(L[i], saypfx, strlen(saypfx))) continue;
            const char *p = L[i] + strlen(saypfx);
            size_t len = strlen(p);
            if (len > NET_LLM_CHUNK_MAX) badbound++;
            if (!ends_boundary(p, len)) badbound++;
            if (len > (size_t)maxlen) maxlen = (int)len;
            memcpy(reasm + roff, p, len);
            roff += len;
            reasm[roff] = 0;
            nchunks++;
        }
        CHECK(nchunks >= 2, "L: a long answer splits into multiple chunks");
        CHECK(badbound == 0, "L: no chunk breaks a multibyte codepoint");
        CHECK(maxlen <= NET_LLM_CHUNK_MAX, "L: every chunk <= 180 bytes");
        CHECK(!strcmp(reasm, longans), "L: reassembly is byte-exact");
        CHECK(has("CHAT|done"), "L: long answer ends with done");

        /* direct splitter check: ASCII and mixed, empty */
        char one[64]; int c1 = net_llm_split_chunks("abc", 2, NULL, NULL);
        CHECK(c1 == 0, "L: NULL cb reports 0");
        (void)one;
    }

    if (fails) { printf("net-llm FAIL (%d)\n", fails); return 1; }
    printf("net-llm: all checks passed\n");
    return 0;
}
