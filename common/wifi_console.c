/* wifi_console.c - see wifi_console.h. The thin on-demand-radio translation
 * over the net port (update.h): one console line in, WIFI| reply lines out.
 * No state machine of its own beyond the single in-flight scan/join job; the
 * port keeps the async worker, this just starts it and drains its result. */
#include "wifi_console.h"
#include "update.h"
#include "wifi_nets.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

/* Task 13 RAM gate: post-join internal free headroom for Task 14 inference.
 * This is NOT the worker creation floor (net_port_esp.c: NET_WORKER_MIN_FREE,
 * 13 KB for the 12 KB net worker stack). The 24 KB target leaves a 4 KB margin
 * over the measured 16-17 KB the wifi image carried before the buffer trim. */
#define RAM_GATE_INTERNAL_MIN  (24 * 1024)

enum { JOB_NONE, JOB_SCAN, JOB_JOIN, JOB_OFF };
static int  s_job;
static bool s_ram_ok;
static int  s_scan_at = -1;           /* next scan row to hand over; -1 = no list in flight */

static void say(wifi_console_out_fn out, void *ctx, const char *line) {
    if (out && line) out(line, ctx);
}

/* NET_ERR_* (update.h) -> the R20 reason token. The allowed set is
 * auth|notfound|timeout|no-radio|bad-args|tls-budget|low-memory; anything the
 * station cannot say more precisely falls back to timeout. */
const char *wifi_console_reason(int err) {
    switch (err) {
    case NET_ERR_PASSWORD: return "auth";
    case NET_ERR_NO_SIGNAL:
    case NET_ERR_NO_NET:   return "notfound";
    case NET_ERR_RADIO:    return "no-radio";
    case NET_ERR_SPACE:    return "low-memory";
    case NET_ERR_ABORTED:  return "timeout";
    default:               return "timeout";
    }
}

/* R21 raw parse: no space tokenizing. `ssid=` is found literally; the SSID runs
 * until the literal ` pass=` (its interior and edge spaces survive, untrimmed).
 * `pass=` is the remainder of the line verbatim; a trailing CR/LF is dropped.
 * Missing either key, or an empty SSID, is bad-args. */
static bool all_space(const char *s) {
    for (; *s; s++) if (!isspace((unsigned char)*s)) return false;
    return true;
}

static bool parse_set(const char *args, char *ssid, size_t ssid_cap, char *pass, size_t pass_cap) {
    const char *sp = strstr(args, "ssid=");
    if (!sp) return false;
    const char *s0 = sp + 5;
    const char *pk = strstr(s0, "pass=");
    if (!pk) return false;
    const char *pe = pk;                                  /* the separator space(s) before pass= are not the SSID */
    while (pe > s0 && pe[-1] == ' ') pe--;
    size_t n = (size_t)(pe - s0);
    if (n >= ssid_cap) n = ssid_cap - 1;
    memcpy(ssid, s0, n); ssid[n] = 0;
    if (all_space(ssid)) return false;
    const char *p0 = pk + 5;
    size_t pl = strlen(p0);
    while (pl && (p0[pl - 1] == '\r' || p0[pl - 1] == '\n')) pl--;
    if (pl >= pass_cap) pl = pass_cap - 1;
    memcpy(pass, p0, pl); pass[pl] = 0;
    return true;
}

/* A scan/join job is in flight: a second verb must not overwrite s_job or queue a
 * second op on the one radio. Refuse with the transient `timeout` class instead
 * of leaning on the worker to reject a busy op. */
static bool busy(void) { return s_job == JOB_SCAN || s_job == JOB_JOIN || s_job == JOB_OFF; }

static void cmd_scan(wifi_console_out_fn out, void *ctx) {
    if (busy()) { say(out, ctx, "WIFI|fail|timeout"); return; }
    if (!net_port_has_radio()) { say(out, ctx, "WIFI|fail|no-radio"); return; }
    s_job = JOB_SCAN;
    s_scan_at = -1;                                  /* a fresh list starts at the top */
    net_port_scan_start();
}

static void cmd_set(const char *args, wifi_console_out_fn out, void *ctx) {
    char ssid[NET_SSID_MAX + 1], pass[NET_PASS_MAX + 1];
    if (!parse_set(args, ssid, sizeof ssid, pass, sizeof pass)) {
        say(out, ctx, "WIFI|fail|bad-args");
        return;
    }
    if (!net_port_has_radio()) { say(out, ctx, "WIFI|fail|no-radio"); return; }
    if (net_port_creds_set(ssid, pass)) {
        char line[NET_SSID_MAX + 16];
        snprintf(line, sizeof line, "WIFI|net|%s", ssid);   /* the saved name echoed; never the password */
        say(out, ctx, line);
    } else {
        say(out, ctx, "WIFI|fail|low-memory");
    }
}

static void cmd_join(wifi_console_out_fn out, void *ctx) {
    if (busy()) { say(out, ctx, "WIFI|fail|timeout"); return; }
    if (!net_port_has_radio()) { say(out, ctx, "WIFI|fail|no-radio"); return; }
    char ssid[NET_SSID_MAX + 1], pass[NET_PASS_MAX + 1];
    if (!net_port_creds_get(ssid, pass)) { say(out, ctx, "WIFI|fail|notfound"); return; }
    say(out, ctx, "WIFI|join|connecting");
    net_port_connect_start(ssid, pass);
    s_job = JOB_JOIN;
}

static void cmd_status(wifi_console_out_fn out, void *ctx) {
    if (!net_port_has_radio()) { say(out, ctx, "WIFI|fail|no-radio"); return; }
    char ip[24] = "none", raw[24] = "";
    if (net_port_ip(raw, sizeof raw)) snprintf(ip, sizeof ip, "%s", raw);
    char line[48];
    snprintf(line, sizeof line, "WIFI|status|ip|%s", ip);
    say(out, ctx, line);
    const wifi_nets_t *w = net_port_nets();
    for (int i = 0; i < w->n; i++) {
        char nl[NET_SSID_MAX + 16];
        snprintf(nl, sizeof nl, "WIFI|net|%s", w->net[i].ssid);   /* SSID is the last field: no | splitting it */
        say(out, ctx, nl);
    }
}

static void cmd_off(wifi_console_out_fn out, void *ctx) {
    if (!net_port_has_radio()) { say(out, ctx, "WIFI|fail|no-radio"); return; }
    if (busy()) { say(out, ctx, "WIFI|fail|timeout"); return; }   /* a second off while one is down: retry later, not queued over it */
    net_port_off_start();                                        /* one-shot job on the net worker; the done/fail line drains in poll() */
    s_job = JOB_OFF;
}

bool wifi_console_handle(const char *line, wifi_console_out_fn out, void *ctx) {
    if (!line || strncmp(line, "wifi", 4) != 0) return false;
    const char *sub = line + 4;
    while (*sub == ' ') sub++;
    char verb[16]; size_t vl = 0;
    while (*sub && *sub != ' ' && vl < sizeof verb - 1) verb[vl++] = *sub++;
    verb[vl] = 0;
    for (char *p = verb; *p; p++) *p = (char)tolower((unsigned char)*p);
    const char *args = sub;

    if (!verb[0]) return false;                       /* bare `wifi`: the director's saved-list branch */
    if (!strcmp(verb, "forget")) return false;        /* `wifi forget`: the director's raw branch owns it */

    if (!strcmp(verb, "scan")) cmd_scan(out, ctx);
    else if (!strcmp(verb, "set")) cmd_set(args, out, ctx);
    else if (!strcmp(verb, "join")) cmd_join(out, ctx);
    else if (!strcmp(verb, "status")) cmd_status(out, ctx);
    else if (!strcmp(verb, "off")) cmd_off(out, ctx);
    else say(out, ctx, "WIFI|fail|bad-args");
    return true;
}

/* The lines these jobs emit travel through reply rings that hold 8 slots each
 * (ble_bridge.c BLE_BRIDGE_SLOTS, remote_ring.h REMOTE_LINE_SLOTS) and drop the
 * oldest on overflow. A finished scan used to hand its whole list over in ONE
 * poll: a full street (NET_SCAN_MAX = 12) pushed 12 rows + done|0 + the
 * "(dropped lines)" marker through 8 slots, and the phone showed 6 rows however
 * many the board had found. Hand the list over SCAN_ROWS_PER_POLL rows per poll
 * instead; 2 + the terminator stay well inside the ring, and the terminator
 * keeps its place at the end of the list. */
#define SCAN_ROWS_PER_POLL 2

static void drain_scan(wifi_console_out_fn out, void *ctx) {
    net_ap_t aps[NET_SCAN_MAX];
    const int n = net_port_scan_results(aps, NET_SCAN_MAX);
    if (s_scan_at < 0 || s_scan_at > n) s_scan_at = 0;
    int end = s_scan_at + SCAN_ROWS_PER_POLL;
    if (end > n) end = n;
    for (int i = s_scan_at; i < end; i++) {
        char line[128];
        snprintf(line, sizeof line, "WIFI|scan|%.32s|%d|%s", aps[i].ssid, aps[i].rssi, aps[i].secured ? "wpa" : "open");
        say(out, ctx, line);
    }
    s_scan_at = end;
    if (s_scan_at >= n) {
        s_scan_at = -1;                               /* the list is out: the job can end */
        say(out, ctx, "WIFI|scan|done|0");            /* R21 terminator: arity-4, harmless to today's parser */
    }
}

static void drain_join(wifi_console_out_fn out, void *ctx) {
    char ip[24] = "none", raw[24] = "";
    if (net_port_ip(raw, sizeof raw)) snprintf(ip, sizeof ip, "%s", raw);
    char line[40];
    snprintf(line, sizeof line, "WIFI|connected|%s", ip);
    say(out, ctx, line);
    const int internal = net_port_internal_free();
    const int psram = net_port_psram_free();
    if (internal >= 0) { snprintf(line, sizeof line, "RAM|internal|%d", internal); say(out, ctx, line); }
    if (psram >= 0)    { snprintf(line, sizeof line, "RAM|psram|%d", psram);       say(out, ctx, line); }
    s_ram_ok = internal >= 0 && internal >= RAM_GATE_INTERNAL_MIN;
    /* One time-sync attempt over the live link, right after the join. start()
     * returns at once: the NTP look runs on the network worker, so this drain (and
     * the tank frame) is never blocked on it. One attempt, no retry; a failed
     * answer leaves no result - the next join can try again, this one does not
     * loop. The firmware side applies the take() result through the boot rebase. */
    net_port_clock_sync_start();
}

void wifi_console_poll(wifi_console_out_fn out, void *ctx) {
    if (s_job == JOB_SCAN) {
        const int st = net_port_scan_state();
        if (st == NET_BUSY) return;
        if (st == NET_FAILED) {
            s_job = JOB_NONE;
            s_scan_at = -1;
            char line[40]; snprintf(line, sizeof line, "WIFI|fail|%s", wifi_console_reason(net_port_fail_reason()));
            say(out, ctx, line);
        } else {
            drain_scan(out, ctx);                     /* one batch per poll; the job holds until the list is out */
            if (s_scan_at < 0) s_job = JOB_NONE;
        }
    } else if (s_job == JOB_JOIN) {
        const int st = net_port_connect_state();
        if (st == NET_BUSY) return;
        s_job = JOB_NONE;
        if (st != NET_DONE) {
            char line[40]; snprintf(line, sizeof line, "WIFI|fail|%s", wifi_console_reason(net_port_fail_reason()));
            say(out, ctx, line);
        } else drain_join(out, ctx);
    } else if (s_job == JOB_OFF) {
        const int st = net_port_off_state();
        if (st == NET_BUSY) return;
        s_job = JOB_NONE;
        if (st == NET_FAILED) {
            char line[40]; snprintf(line, sizeof line, "WIFI|fail|%s", wifi_console_reason(net_port_fail_reason()));
            say(out, ctx, line);
        } else {
            say(out, ctx, "WIFI|off");
        }
    }
}

bool wifi_console_ram_ok(void) { return s_ram_ok; }

bool wifi_console_take_clock_sync(int64_t *unix_out, int64_t *at_us) {
    return net_port_clock_sync_take(unix_out, at_us);
}
