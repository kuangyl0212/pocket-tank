/* net_llm.c — see net_llm.h. The platform-independent chat turn: verb parse,
 * the RAM/radio/https gates, the request body, the cJSON extraction and the
 * UTF-8 chunking. Every platform call goes through the seam; the device binding
 * (net_llm_esp.c) and the host fake both implement it. */
#include "net_llm.h"
#include "update.h"            /* NET_IDLE / NET_BUSY / NET_DONE / NET_FAILED */
#include "cJSON.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#define URL_CAP   161
#define MODEL_CAP  65
#define TEXT_CAP  512
#define BODY_CAP  1024

static const net_llm_seam_t *s_seam;

enum { ST_IDLE, ST_CONNECTING, ST_REQUEST };
static volatile int s_state;
static char s_text[TEXT_CAP];
static char s_url[URL_CAP];
static char s_body[BODY_CAP];

void net_llm_set_seam(const net_llm_seam_t *seam) { s_seam = seam; }

/* ---- reply helpers ---- */
static void say(net_llm_out_fn out, void *ctx, const char *line) {
    if (out && line) out(line, ctx);
}
static void err(net_llm_out_fn out, void *ctx, const char *reason) {
    char line[48];
    snprintf(line, sizeof line, "CHAT|err|%s", reason);
    say(out, ctx, line);
}

/* strip a trailing CR/LF and trailing spaces (the raw NUS line keeps its interior) */
static void trim_tail(char *s) {
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\r' || s[n - 1] == '\n' || s[n - 1] == ' ')) s[--n] = 0;
}

static size_t json_escape(char *dst, size_t cap, const char *src) {
    size_t n = 0;
    for (const char *p = src; *p && n + 2 < cap; p++) {
        unsigned char c = (unsigned char)*p;
        switch (c) {
        case '"':  dst[n++] = '\\'; dst[n++] = '"'; break;
        case '\\': dst[n++] = '\\'; dst[n++] = '\\'; break;
        case '\n': dst[n++] = '\\'; dst[n++] = 'n'; break;
        case '\r': dst[n++] = '\\'; dst[n++] = 'r'; break;
        case '\t': dst[n++] = '\\'; dst[n++] = 't'; break;
        default:
            if (c < 0x20) n += (size_t)snprintf(dst + n, cap - n, "\\u%04x", c);
            else dst[n++] = (char)c;
        }
    }
    dst[n] = 0;
    return n;
}

/* ---- settings (`llm url|key|model|show`) ---- */
static void cmd_show(net_llm_out_fn out, void *ctx) {
    char url[URL_CAP] = "", model[MODEL_CAP] = "", keybuf[128] = "";
    s_seam->store_get("url", url, sizeof url);
    s_seam->store_get("model", model, sizeof model);
    const char *key = "no";
    if (s_seam->store_get("key", keybuf, sizeof keybuf) && keybuf[0]) key = "yes";
    /* the key itself never rides a reply line: only yes/no here. */
    char line[360];
    snprintf(line, sizeof line, "LLM|show|url=%s|model=%s|key=%s", url, model, key);
    say(out, ctx, line);
}

static bool cmd_llm(const char *args, net_llm_out_fn out, void *ctx) {
    const char *p = args;
    while (*p == ' ') p++;
    char verb[16]; size_t vl = 0;
    while (*p && *p != ' ' && vl < sizeof verb - 1) verb[vl++] = *p++;
    verb[vl] = 0;
    for (char *q = verb; *q; q++) *q = (char)tolower((unsigned char)*q);
    while (*p == ' ') p++;
    char val[URL_CAP];
    snprintf(val, sizeof val, "%s", p);
    trim_tail(val);

    if (!strcmp(verb, "url"))    { s_seam->store_set("url", val); return true; }
    if (!strcmp(verb, "model"))  { s_seam->store_set("model", val); return true; }
    if (!strcmp(verb, "key"))    { s_seam->store_set("key", val); return true; }   /* never echoed */
    if (!strcmp(verb, "show"))   { cmd_show(out, ctx); return true; }
    err(out, ctx, "bad-args");
    return true;
}

/* Shared endpoint gate, run on both the connected path and the deferred-join
 * DONE transition. Empty store -> bad-args; https (any case) -> tls-budget;
 * anything that is not a lowercase http:// LAN endpoint -> bad-args. Returns
 * true when the request may proceed. */
static bool url_gate(net_llm_out_fn out, void *ctx) {
    char url[URL_CAP] = "";
    s_seam->store_get("url", url, sizeof url);
    if (!url[0]) { err(out, ctx, "bad-args"); return false; }
    if (!strncmp(url, "http://", 7)) return true;
    char lower[URL_CAP];
    size_t n = strlen(url);
    if (n >= sizeof lower) n = sizeof lower - 1;
    for (size_t i = 0; i < n; i++) lower[i] = (char)tolower((unsigned char)url[i]);
    lower[n] = 0;
    if (!strncmp(lower, "https://", 8)) { err(out, ctx, "tls-budget"); return false; }
    err(out, ctx, "bad-args");
    return false;
}

/* ---- the chat turn ---- */
static void begin_request(void) {
    char model[MODEL_CAP] = "", url[URL_CAP] = "";
    s_seam->store_get("model", model, sizeof model);
    s_seam->store_get("url", url, sizeof url);
    char esc_text[TEXT_CAP], esc_model[MODEL_CAP];
    json_escape(esc_text, sizeof esc_text, s_text);
    json_escape(esc_model, sizeof esc_model, model[0] ? model : "default");
    snprintf(s_body, sizeof s_body,
        "{\"model\":\"%s\",\"messages\":[{\"role\":\"system\",\"content\":\"你是鱼缸里的小助手，回答简短友好。\"},"
        "{\"role\":\"user\",\"content\":\"%s\"}],\"temperature\":0.4,\"max_tokens\":220}",
        esc_model, esc_text);
    snprintf(s_url, sizeof s_url, "%s", url);
    s_seam->http_begin(s_url, s_body);
}

static bool cmd_chat(const char *args, net_llm_out_fn out, void *ctx) {
    const char *text = args;
    while (*text == ' ') text++;
    if (!s_seam) { err(out, ctx, "no-wifi"); return true; }
    if (!s_seam->has_radio()) { err(out, ctx, "no-wifi"); return true; }
    if (s_state != ST_IDLE) { err(out, ctx, "busy"); return true; }
    const int internal = s_seam->internal_free();
    if (internal >= 0 && internal < NET_LLM_RAM_MIN) { err(out, ctx, "low-memory"); return true; }
    if (!text[0]) { err(out, ctx, "bad-args"); return true; }

    char ip[24] = "";
    if (!s_seam->ip(ip, sizeof ip)) {
        if (!s_seam->join_saved()) { err(out, ctx, "no-wifi"); return true; }
        snprintf(s_text, sizeof s_text, "%s", text);
        s_state = ST_CONNECTING;
        return true;
    }

    if (!url_gate(out, ctx)) return true;
    snprintf(s_text, sizeof s_text, "%s", text);
    begin_request();
    s_state = ST_REQUEST;
    return true;
}

bool net_llm_handle(const char *line, net_llm_out_fn out, void *ctx) {
    if (!line) return false;
    if (!strncmp(line, "llm", 3) && (!line[3] || line[3] == ' ')) return cmd_llm(line + 3, out, ctx);
    if (!strncmp(line, "chat", 4) && (!line[4] || line[4] == ' ')) return cmd_chat(line + 4, out, ctx);
    return false;
}

/* ---- cJSON extraction ---- */
static const char *extract_content(const char *resp, char *out, size_t cap) {
    cJSON *root = cJSON_Parse(resp);
    if (!root) return NULL;
    const cJSON *choices = cJSON_GetObjectItem(root, "choices");
    const cJSON *first = cJSON_IsArray(choices) ? cJSON_GetArrayItem(choices, 0) : NULL;
    const cJSON *msg = first ? cJSON_GetObjectItem(first, "message") : NULL;
    const cJSON *content = msg ? cJSON_GetObjectItem(msg, "content") : NULL;
    if (!cJSON_IsString(content)) { cJSON_Delete(root); return NULL; }
    snprintf(out, cap, "%s", content->valuestring);
    cJSON_Delete(root);
    return out;
}

/* The narrow command shape (docs/chat-protocol.md): the whole reply is a JSON
 * object with one non-empty string `cmd`, whose leading verb is in the tiny
 * allowlist. Nothing else is treated as a command; no command language. */
static const char *CMD_VERBS[] = { "feed", "tap", "light", "name", "say" };
static bool cmd_allowlisted(const char *cmd) {
    char verb[32]; size_t n = 0;
    while (*cmd && *cmd != ' ' && n < sizeof verb - 1) verb[n++] = *cmd++;
    verb[n] = 0;
    for (size_t i = 0; i < sizeof CMD_VERBS / sizeof CMD_VERBS[0]; i++)
        if (!strcmp(verb, CMD_VERBS[i])) return true;
    return false;
}

static const char *extract_cmd(const char *content, char *out, size_t cap) {
    cJSON *root = cJSON_Parse(content);
    if (!root || !cJSON_IsObject(root)) { cJSON_Delete(root); return NULL; }
    const cJSON *cmd = cJSON_GetObjectItem(root, "cmd");
    if (!cJSON_IsString(cmd) || !cmd->valuestring[0] || !cmd_allowlisted(cmd->valuestring)) {
        cJSON_Delete(root);
        return NULL;
    }
    char esc[128];
    json_escape(esc, sizeof esc, cmd->valuestring);
    snprintf(out, cap, "{\"cmd\":\"%s\"}", esc);
    cJSON_Delete(root);
    return out;
}

/* ---- the UTF-8 splitter (also unit-tested on the host) ---- */
static int utf8_lead_len(unsigned char c) {
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

int net_llm_split_chunks(const char *src, size_t max,
                        void (*cb)(const char *chunk, size_t len, void *ctx), void *ctx) {
    if (!src || !cb || !max) return 0;
    int count = 0;
    size_t n = strlen(src), off = 0;
    while (off < n) {
        size_t start = off;
        while (off < n) {
            size_t cp = utf8_lead_len((unsigned char)src[off]);
            if (off - start + cp > max) break;
            off += cp;
        }
        if (off == start) off += utf8_lead_len((unsigned char)src[off]);   /* one codepoint bigger than the cap */
        cb(src + start, off - start, ctx);
        count++;
    }
    return count;
}

struct chunk_sink { net_llm_out_fn out; void *ctx; };
static void chunk_cb(const char *chunk, size_t len, void *ctx) {
    struct chunk_sink *c = ctx;
    char line[NET_LLM_CHUNK_MAX + 16];
    snprintf(line, sizeof line, "CHAT|say|%.*s", (int)len, chunk);
    c->out(line, c->ctx);
}

void net_llm_poll(net_llm_out_fn out, void *ctx) {
    if (!s_seam) return;
    if (s_state == ST_CONNECTING) {
        const int st = s_seam->connect_state();
        if (st == NET_DONE) {
            if (!url_gate(out, ctx)) { s_state = ST_IDLE; return; }
            begin_request();
            s_state = ST_REQUEST;
        }
        else if (st == NET_FAILED || st == NET_IDLE) { err(out, ctx, "no-wifi"); s_state = ST_IDLE; }
        return;
    }
    if (s_state != ST_REQUEST) return;

    int status = 0;
    char resp[NET_LLM_BODY_CAP];
    resp[0] = 0;
    bool done = s_seam->http_result(&status, resp, sizeof resp);
    if (!done) return;
    s_state = ST_IDLE;

    if (status == 0) { err(out, ctx, "timeout"); return; }
    if (status < 200 || status >= 300) {
        char line[40];
        snprintf(line, sizeof line, "CHAT|err|http-%d", status);
        say(out, ctx, line);
        return;
    }

    char content[1024];
    if (!extract_content(resp, content, sizeof content) || !content[0]) { err(out, ctx, "bad-args"); return; }

    char cmd[192];
    if (extract_cmd(content, cmd, sizeof cmd)) {
        char line[220];
        snprintf(line, sizeof line, "CHAT|cmd|%s", cmd);
        say(out, ctx, line);
        return;
    }

    struct chunk_sink sink = { out, ctx };
    net_llm_split_chunks(content, NET_LLM_CHUNK_MAX, chunk_cb, &sink);
    say(out, ctx, "CHAT|done");
}
