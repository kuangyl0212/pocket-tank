/* selftest_wifi_console.c - host gate for the Task 13a wifi console (R20/R21).
 *
 * Plain gcc, no SDL. Builds common/wifi_console.c beside the sim net port; a
 * sink captures every reply line the way the firmware's BLE OUT/tee path would.
 *
 * A. The no-radio contract: a build without the radio answers
 *    WIFI|fail|no-radio to scan / join / status / off / set, never silence;
 *    a `wifi set` missing ssid= or pass= (or with an empty ssid) answers
 *    WIFI|fail|bad-args before the radio is asked.
 * B. R21 raw parse: SSIDs with spaces survive untrimmed, the password is the
 *    remainder verbatim, a double space before pass= does not crash, a missing
 *    pass= is bad-args.
 * C. Scan streams rows and ends with the WIFI|scan|done|0 terminator; a
 *    crowded street (12 APs) hands every row over in batches, because the
 *    reply rings hold 8 lines and a single burst of 12 + done lost rows.
 * D. Join says connecting, then connected|<ip>; status reports the IP and the
 *    saved network (never the password); off says WIFI|off.
 */
#define _DEFAULT_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <unistd.h>
#include <time.h>

#include "update.h"
#include "wifi_nets.h"
#include "wifi_console.h"

void net_port_sim_set_radio(bool on);
void net_port_sim_set_clock_sync(bool ok);
int  net_port_sim_clock_sync_calls(void);
int  net_port_sim_clock_sync_taken(void);
void net_port_sim_set_internal_free(int bytes);
void net_sim_empty_scan(void);
void net_sim_default_scan(void);
void net_sim_see(const char *const *names, int n);
void net_sim_advance(float dt);
void net_sim_off_fail(bool fail);
int  net_port_sim_off_calls(void);
const char *update_target_board(void) { return "amoled18"; }

static int fails;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n", (msg)); fails++; } } while (0)

#define MAX_LINES 40
#define LINE_CAP  160
static char s_lines[MAX_LINES][LINE_CAP];
static int  s_n;

static void sink(const char *line, void *ctx) {
    (void)ctx;
    if (s_n < MAX_LINES) snprintf(s_lines[s_n++], LINE_CAP, "%s", line);
}
static void sink_reset(void) { s_n = 0; }
static bool has_line(const char *prefix) {
    for (int i = 0; i < s_n; i++) if (!strncmp(s_lines[i], prefix, strlen(prefix))) return true;
    return false;
}
static bool console(const char *line) {
    sink_reset();
    return wifi_console_handle(line, sink, NULL);
}

/* A finished scan hands its list over across several polls; keep polling until
 * the terminator lands (or the budget runs out). Returns the poll count. */
static int poll_scan_until_done(int max_calls) {
    for (int c = 0; c < max_calls; c++) {
        wifi_console_poll(sink, NULL);
        if (has_line("WIFI|scan|done|0")) return c + 1;
    }
    return max_calls;
}

/* The firmware's reply rings (ble_bridge.c BLE_BRIDGE_SLOTS, remote_ring.h
 * REMOTE_LINE_SLOTS) hold 8 lines and drop the oldest on overflow. The console
 * drains one batch per tick, so the ring is emptied (delivered to the phone)
 * between polls: this models exactly that and counts every line that would
 * have been dropped inside a single batch. */
#define RING_SLOTS 8
static char g_ring[RING_SLOTS][LINE_CAP];
static int  g_ring_n;
static int  g_ring_drops;
static void ring_reset(void) { g_ring_n = 0; g_ring_drops = 0; }
static void ring_push(const char *line) {
    if (g_ring_n == RING_SLOTS) {
        memmove(g_ring[0], g_ring[1], (RING_SLOTS - 1) * LINE_CAP);
        g_ring_n--;
        g_ring_drops++;
    }
    snprintf(g_ring[g_ring_n++], LINE_CAP, "%s", line);
}

int main(void) {
    char ssid[NET_SSID_MAX + 1], pass[NET_PASS_MAX + 1];
    /* isolate the sim store from any ~/.cache fixture: a private temp file */
    setenv("POCKET_TANK_WIFI", "/tmp/pt-wifi-console-test", 1);
    unlink("/tmp/pt-wifi-console-test");
    unlink("/tmp/pt-wifi-console-test.nets");

    /* ---------- A. the no-radio contract ---------- */
    net_port_sim_set_radio(false);

    CHECK(console("wifi scan") && has_line("WIFI|fail|no-radio"), "no-radio: wifi scan -> no-radio");
    CHECK(console("wifi join") && has_line("WIFI|fail|no-radio"), "no-radio: wifi join -> no-radio");
    CHECK(console("wifi status") && has_line("WIFI|fail|no-radio"), "no-radio: wifi status -> no-radio");
    CHECK(console("wifi off") && has_line("WIFI|fail|no-radio"), "no-radio: wifi off -> no-radio");
    CHECK(console("wifi set ssid=X pass=Y") && has_line("WIFI|fail|no-radio"), "no-radio: wifi set (valid args) -> no-radio");

    sink_reset();
    CHECK(console("wifi set ssid=X") && has_line("WIFI|fail|bad-args"), "bad-args: missing pass=");
    sink_reset();
    CHECK(console("wifi set pass=Y") && has_line("WIFI|fail|bad-args"), "bad-args: missing ssid=");
    sink_reset();
    CHECK(console("wifi set ssid=  pass=Y") && has_line("WIFI|fail|bad-args"), "bad-args: empty ssid");

    /* ---------- B. R21 raw parse, radio on ---------- */
    net_port_sim_set_radio(true);

    sink_reset();
    CHECK(console("wifi set ssid=My Net pass=hunter2"), "set: consumed");
    CHECK(net_port_creds_get(ssid, pass), "set: creds stored");
    CHECK(!strcmp(ssid, "My Net"), "R21: SSID keeps the interior space (\"My Net\")");
    CHECK(!strcmp(pass, "hunter2"), "R21: password verbatim (\"hunter2\")");

    sink_reset();
    CHECK(console("wifi set ssid=X  pass=Y"), "set: double space consumed, no crash");
    CHECK(net_port_creds_get(ssid, pass), "set: second creds stored");
    CHECK(!strcmp(ssid, "X"), "R21: SSID \"X\"");
    CHECK(!strcmp(pass, "Y"), "R21: pass \"Y\"");

    sink_reset();
    CHECK(console("wifi set ssid=OnlyName") && has_line("WIFI|fail|bad-args"), "bad-args: pass= absent on a radio build too");

    /* the earlier "My Net" record must still be in the saved list (never the password on the wire) */
    const wifi_nets_t *w = net_port_nets();
    bool saw_mynet = false;
    for (int i = 0; i < w->n; i++) if (!strcmp(w->net[i].ssid, "My Net")) saw_mynet = true;
    CHECK(saw_mynet, "set: \"My Net\" still in the saved list");

    /* ---------- C. scan: rows + terminator ---------- */
    sink_reset();
    CHECK(console("wifi scan"), "scan: consumed");
    net_sim_advance(1.5f);
    CHECK(poll_scan_until_done(20) >= 1, "scan: drained within the poll budget");
    CHECK(has_line("WIFI|scan|"), "scan: at least one AP row");
    CHECK(has_line("WIFI|scan|done|0"), "scan: done terminator WIFI|scan|done|0");

    /* ---------- D. join -> connected; status; off ---------- */
    /* re-store a joinable network (the sim refuses a password starting "wrong", and Ghost is out of range) */
    net_port_creds_set("My Net", "hunter2");

    sink_reset();
    CHECK(console("wifi join"), "join: consumed");
    CHECK(has_line("WIFI|join|connecting"), "join: WIFI|join|connecting");
    net_sim_advance(1.5f);
    wifi_console_poll(sink, NULL);
    CHECK(has_line("WIFI|connected|"), "join: WIFI|connected|<ip>");
    CHECK(has_line("RAM|internal|"), "RAM gate: RAM|internal|<bytes> logged after join");

    sink_reset();
    CHECK(console("wifi status"), "status: consumed");
    CHECK(has_line("WIFI|status|ip|"), "status: WIFI|status|ip|<ip>");
    CHECK(has_line("WIFI|net|My Net"), "status: WIFI|net|<ssid> for the saved network");
    for (int i = 0; i < s_n; i++) CHECK(!strstr(s_lines[i], "hunter2"), "status: no password on the wire");

    sink_reset();
    CHECK(console("wifi off"), "off: consumed");
    net_sim_advance(0.5f);
    wifi_console_poll(sink, NULL);
    CHECK(has_line("WIFI|off"), "off: WIFI|off");

    /* ---------- E. fail-reason mapping ---------- */
    CHECK(!strcmp(wifi_console_reason(NET_ERR_PASSWORD), "auth"), "reason: PASSWORD -> auth");
    CHECK(!strcmp(wifi_console_reason(NET_ERR_NO_SIGNAL), "notfound"), "reason: NO_SIGNAL -> notfound");
    CHECK(!strcmp(wifi_console_reason(NET_ERR_NO_NET), "notfound"), "reason: NO_NET -> notfound");
    CHECK(!strcmp(wifi_console_reason(NET_ERR_SPACE), "low-memory"), "reason: SPACE -> low-memory");
    CHECK(!strcmp(wifi_console_reason(NET_ERR_ABORTED), "timeout"), "reason: ABORTED -> timeout");
    CHECK(!strcmp(wifi_console_reason(NET_ERR_RADIO), "no-radio"), "reason: RADIO -> no-radio");
    CHECK(!strcmp(wifi_console_reason(NET_ERR_DOWNLOAD), "timeout"), "reason: other err -> timeout");

    /* ---------- F. one post-join sync, started off the draining path (R23) ---------- */
    net_port_sim_set_internal_free(-1);
    net_port_sim_set_clock_sync(true);
    net_port_creds_set("My Net", "hunter2");
    const int calls_before = net_port_sim_clock_sync_calls();
    const int taken_before = net_port_sim_clock_sync_taken();
    sink_reset();
    CHECK(console("wifi join"), "join: consumed (clock case)");
    net_sim_advance(1.5f);
    const clock_t t0 = clock();
    wifi_console_poll(sink, NULL);                          /* drains the join: connected/RAM, then kicks the sync worker */
    const double drain_ms = (double)(clock() - t0) * 1000.0 / CLOCKS_PER_SEC;
    CHECK(has_line("WIFI|connected|"), "join: connected (clock case)");
    CHECK(net_port_sim_clock_sync_calls() == calls_before + 1, "clock: exactly one sync start after a join");
    CHECK(net_port_sim_clock_sync_taken() == taken_before, "clock: the drain does not await the sync result");
    CHECK(drain_ms < 100.0, "clock: the drain does not block on the sync seam");
    int64_t cu = 0, ca = 0;
    CHECK(wifi_console_take_clock_sync(&cu, &ca) && cu > 0, "clock: the pending sync result is handed over on a later poll");
    int64_t cu2 = 0, ca2 = 0;
    CHECK(!wifi_console_take_clock_sync(&cu2, &ca2), "clock: the pending result is handed over once");

    net_port_sim_set_clock_sync(false);                    /* a sync that gets no answer */
    sink_reset();
    CHECK(console("wifi join"), "join: consumed (clock fail case)");
    net_sim_advance(1.5f);
    wifi_console_poll(sink, NULL);
    int64_t cf = 0, caf = 0;
    CHECK(!wifi_console_take_clock_sync(&cf, &caf), "clock: a failed sync hands no result; no retry");

    /* ---------- G. RAM psram line and the 24 KB gate ---------- */
    net_port_sim_set_internal_free(64 * 1024);
    sink_reset();
    CHECK(console("wifi join"), "join: consumed (RAM pass case)");
    net_sim_advance(1.5f);
    wifi_console_poll(sink, NULL);
    CHECK(has_line("RAM|internal|"), "RAM: internal line emitted");
    CHECK(has_line("RAM|psram|"), "RAM: psram line emitted");
    CHECK(wifi_console_ram_ok(), "RAM: 64 KB internal passes the 24 KB gate");

    net_port_sim_set_internal_free(4 * 1024);
    sink_reset();
    CHECK(console("wifi join"), "join: consumed (RAM fail case)");
    net_sim_advance(1.5f);
    wifi_console_poll(sink, NULL);
    CHECK(!wifi_console_ram_ok(), "RAM: 4 KB internal fails the 24 KB gate");
    net_port_sim_set_internal_free(-1);                    /* restore the host baseline */

    /* ---------- H. an empty scan still ends with the terminator ---------- */
    net_sim_empty_scan();
    sink_reset();
    CHECK(console("wifi scan"), "scan: consumed (empty street)");
    net_sim_advance(1.5f);
    wifi_console_poll(sink, NULL);
    int scan_rows = 0;
    for (int i = 0; i < s_n; i++)
        if (!strncmp(s_lines[i], "WIFI|scan|", 10) && strcmp(s_lines[i], "WIFI|scan|done|0")) scan_rows++;
    CHECK(scan_rows == 0, "scan: an empty street reports no AP rows");
    CHECK(has_line("WIFI|scan|done|0"), "scan: an empty scan still sends done|0");
    net_sim_default_scan();

    /* ---------- H2. a crowded street: 12 APs, batched, not one lost ----------
     * The reply rings that carry these lines hold 8 slots (ble_bridge.c
     * BLE_BRIDGE_SLOTS, remote_ring.h REMOTE_LINE_SLOTS). A single burst of
     * 12 rows + done|0 overflowed them, the drop marker then pushed out even
     * more, and the phone showed 6 rows however many the board had found. */
    static const char *const CROWD[12] = {
        "Crowd-01", "Crowd-02", "Crowd-03", "Crowd-04", "Crowd-05", "Crowd-06",
        "Crowd-07", "Crowd-08", "Crowd-09", "Crowd-10", "Crowd-11", "Crowd-12",
    };
    net_sim_see(CROWD, 12);
    sink_reset();
    CHECK(console("wifi scan"), "crowded: scan consumed");
    net_sim_advance(1.5f);
    int crowd_rows = 0, worst_tick = 0, crowd_ticks = 0, crowd_drops = 0;
    bool crowd_done = false;
    while (!crowd_done && crowd_ticks < 20) {
        const int before = s_n;
        ring_reset();
        wifi_console_poll(sink, NULL);
        crowd_ticks++;
        if (s_n - before > worst_tick) worst_tick = s_n - before;
        for (int i = before; i < s_n; i++) {
            ring_push(s_lines[i]);
            if (!strcmp(s_lines[i], "WIFI|scan|done|0")) crowd_done = true;
            else if (!strncmp(s_lines[i], "WIFI|scan|", 10)) crowd_rows++;
        }
        crowd_drops += g_ring_drops;
    }
    CHECK(crowd_rows == 12, "crowded: all 12 AP rows reach the app (a 12-row burst left 6 after the 8-line ring)");
    CHECK(crowd_drops == 0, "crowded: not one line overflows the 8-line reply ring the phone drains");
    CHECK(crowd_done, "crowded: the terminator still closes the list");
    CHECK(worst_tick <= 8, "crowded: no single poll floods the 8-line reply ring");
    CHECK(crowd_ticks >= 2, "crowded: the list is handed over in batches, not one burst");
    CHECK(s_n > 0 && !strcmp(s_lines[s_n - 1], "WIFI|scan|done|0"), "crowded: done|0 is the last line on the wire");
    net_sim_see(NULL, 0);

    /* ---------- I. disconnected status IP sentinel ---------- */
    sink_reset();
    CHECK(console("wifi off"), "off: consumed (status case)");
    net_sim_advance(0.5f);
    wifi_console_poll(sink, NULL);
    sink_reset();
    CHECK(console("wifi status"), "status: consumed (disconnected)");
    CHECK(has_line("WIFI|status|ip|none"), "status: disconnected reports ip|none");

    /* ---------- J. a second verb while a job is in flight is refused, not overwritten ---------- */
    sink_reset();
    CHECK(console("wifi scan"), "scan: started (busy case)");
    sink_reset();
    CHECK(console("wifi join"), "join: refused while scanning");
    CHECK(has_line("WIFI|fail|timeout"), "busy: join while scanning -> fail|timeout");
    sink_reset();
    CHECK(console("wifi scan"), "scan: refused a second time");
    CHECK(has_line("WIFI|fail|timeout"), "busy: second scan -> fail|timeout");
    net_sim_advance(1.5f);
    poll_scan_until_done(20);
    CHECK(has_line("WIFI|scan|done|0"), "busy: the original scan still completes (job not overwritten)");

    /* ---------- K. async off (fix round 2): the teardown runs on the worker, the handle returns at once ---------- */
    net_sim_off_fail(false);
    net_port_creds_set("My Net", "hunter2");
    sink_reset();
    CHECK(console("wifi join"), "join: consumed (off case)");
    net_sim_advance(1.5f);
    wifi_console_poll(sink, NULL);
    CHECK(has_line("WIFI|connected|"), "off: joined before the off");

    const int off_calls_before = net_port_sim_off_calls();
    sink_reset();
    const clock_t off0 = clock();
    CHECK(console("wifi off"), "off: consumed");
    const double off_ms = (double)(clock() - off0) * 1000.0 / CLOCKS_PER_SEC;
    CHECK(!has_line("WIFI|off"), "off: the done token is not emitted from the draining handle");
    CHECK(!has_line("WIFI|fail|"), "off: no failure at handle time");
    CHECK(off_ms < 100.0, "off: the handle does not block on the teardown");
    CHECK(net_port_sim_off_calls() == off_calls_before + 1, "off: exactly one off job started");

    /* a second off while one is in flight is refused, not queued over the first */
    sink_reset();
    CHECK(console("wifi off"), "off: second off consumed");
    CHECK(has_line("WIFI|fail|timeout"), "off: second off while busy -> fail|timeout");

    net_sim_advance(0.5f);
    sink_reset();
    wifi_console_poll(sink, NULL);
    CHECK(has_line("WIFI|off"), "off: WIFI|off emitted once the worker reports down");
    CHECK(net_port_sim_off_calls() == off_calls_before + 1, "off: the shutdown ran exactly once");

    /* a refused shutdown yields one failure token and leaves the console accepting */
    net_sim_off_fail(true);
    sink_reset();
    CHECK(console("wifi off"), "off: failed case consumed");
    net_sim_advance(0.5f);
    wifi_console_poll(sink, NULL);
    CHECK(has_line("WIFI|fail|"), "off: a refused shutdown answers one failure token");
    sink_reset();
    CHECK(console("wifi status"), "off: console still accepts status after the failure");
    CHECK(has_line("WIFI|status|"), "off: status answered after the failed shutdown");
    net_sim_off_fail(false);

    if (fails) { printf("wifi-console FAIL (%d)\n", fails); return 1; }
    printf("wifi-console: all checks passed\n");
    return 0;
}
