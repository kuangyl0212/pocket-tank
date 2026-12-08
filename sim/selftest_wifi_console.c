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
 * C. Scan streams rows and ends with the WIFI|scan|done|0 terminator.
 * D. Join says connecting, then connected|<ip>; status reports the IP and the
 *    saved network (never the password); off says WIFI|off.
 */
#define _DEFAULT_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <unistd.h>

#include "update.h"
#include "wifi_nets.h"
#include "wifi_console.h"

void net_port_sim_set_radio(bool on);
void net_sim_advance(float dt);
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
    wifi_console_poll(sink, NULL);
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
    CHECK(console("wifi off") && has_line("WIFI|off"), "off: WIFI|off");

    if (fails) { printf("wifi-console FAIL (%d)\n", fails); return 1; }
    printf("wifi-console: all checks passed\n");
    return 0;
}
