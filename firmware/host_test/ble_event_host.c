/* ble_event_host.c — host test for the compact BLE event lines and the notice
 * heartbeat state machine (Task 1).
 *   cc -std=c11 -O2 -DTANK_240SQ=1 -Icommon -Ifirmware/main -o /tmp/ble-event-test firmware/host_test/ble_event_host.c firmware/main/ble_event.c && /tmp/ble-event-test
 * Pure C, no IDF deps; the module under test is firmware/main/ble_event.c.
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "ble_event.h"
#include "tank.h"
#include "setup.h"
#include "octopus.h"

static char got[320];
static int fails;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n  got: \"%s\"\n", (msg), got); fails++; } } while (0)

static setup_view_t no_setup(void) { setup_view_t v; memset(&v, 0, sizeof v); v.page = -1; return v; }

/* Local wrapper: pass NULL octo (board reports no octopus) or a 25-int mirror. */
static int ui_step(ble_event_ui_state_t *ui, int sel, int tool, const char *modal,
                   bool pill, bool lock, bool night, const setup_view_t *setup,
                   int64_t now_us, char *buf, int cap, const int *octo, int octo_n) {
    return ble_event_ui_step(ui, sel, tool, modal, pill, lock, night, setup,
                             now_us, buf, cap, octo, octo_n);
}

static void test_sound(int *fails);

int main(void) {
    /* sd */
    ble_event_sd(got, sizeof got, 1);
    CHECK (!strcmp(got, "{\"e\":\"sd\",\"n\":1}\n"), "sd line");

    /* notice 首次 up：6.00 s */
    ble_event_notice_state_t st = {0};
    notice_t nt = {0};
    nt.kind = NOTICE_MILESTONE; nt.fish = 2; nt.bit = 4096u; nt.age = 0.0f;
    CHECK (ble_event_notice_step(&st, &nt, 0, got, sizeof got) > 0, "first up");
    CHECK (!strcmp(got, "{\"e\":\"nt\",\"k\":0,\"f\":2,\"b\":4096,\"l\":6.00}\n"), "first up line");

    /* 0.5 s 后同一公告：不发 */
    CHECK (ble_event_notice_step(&st, &nt, 500000, got, sizeof got) == 0, "no heartbeat before 1 s");

    /* 1.0 s：心跳，剩 5.00 s */
    nt.age = 1.0f;
    CHECK (ble_event_notice_step(&st, &nt, 1000000, got, sizeof got) > 0, "heartbeat at 1 s");
    CHECK (!strcmp(got, "{\"e\":\"nt\",\"k\":0,\"f\":2,\"b\":4096,\"l\":5.00}\n"), "heartbeat line");

    /* 等用户点掉的类型：l = -1.00 */
    ble_event_notice_state_t st2 = {0};
    nt.kind = NOTICE_MODEL_DAMAGED; nt.age = 10.0f;
    CHECK (ble_event_notice_step(&st2, &nt, 0, got, sizeof got) > 0, "indefinite up");
    CHECK (!strcmp(got, "{\"e\":\"nt\",\"k\":6,\"f\":2,\"b\":4096,\"l\":-1.00}\n"), "indefinite line");

    /* 结束只发一次 nx */
    CHECK (ble_event_notice_step(&st2, NULL, 2000000, got, sizeof got) > 0, "gone");
    CHECK (!strcmp(got, "{\"e\":\"nx\"}\n"), "gone line");
    CHECK (ble_event_notice_step(&st2, NULL, 3000000, got, sizeof got) == 0, "gone once");

    /* 同一个 notice 在 nx 之后重新出现：必须再发 */
    CHECK (ble_event_notice_step(&st2, &nt, 4000000, got, sizeof got) > 0, "re-up after gone");

    /* cap 太小：返回 0、buf 空、状态不推进 */
    ble_event_notice_state_t st3 = {0};
    char tiny[8] = "x";
    CHECK (ble_event_notice_step(&st3, &nt, 0, tiny, sizeof tiny) == 0, "cap too small");
    CHECK (tiny[0] == 0, "cap too small leaves empty");
    CHECK (ble_event_notice_step(&st3, &nt, 0, got, sizeof got) > 0, "state not advanced");

    /* ui snapshot line: first frame, quiet before 1 s, change emits, heartbeat */
    ble_event_ui_state_t ui = {0};
    setup_view_t sv = no_setup();
    CHECK(ui_step(&ui, -1, TOOL_HAND, "", false, false, false, &sv, 0, got, sizeof got, NULL, 0) > 0,
          "ui first frame");
    CHECK(!strcmp(got, "{\"t\":\"ui\",\"sel\":-1,\"tool\":0,\"modal\":\"\",\"pill\":0,\"lock\":0,\"night\":0,\"setup\":[-1,0,0,0,0,0,0,0],\"octo\":[0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]}\n"),
          "ui first frame line");
    CHECK(ui_step(&ui, -1, TOOL_HAND, "", false, false, false, &sv, 500000, got, sizeof got, NULL, 0) == 0,
          "ui quiet before 1 s");
    CHECK(ui_step(&ui, 3, TOOL_HAND, "", false, false, false, &sv, 600000, got, sizeof got, NULL, 0) > 0,
          "ui card open emits");
    CHECK(strstr(got, "\"sel\":3") != NULL, "ui frame carries sel=3");
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "", false, false, false, &sv, 700000, got, sizeof got, NULL, 0) > 0,
          "ui tool switch emits");
    CHECK(strstr(got, "\"tool\":1") != NULL, "ui frame carries tool=1");
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &sv, 800000, got, sizeof got, NULL, 0) > 0,
          "ui modal emits");
    CHECK(strstr(got, "\"modal\":\"give\"") != NULL, "ui frame carries modal give");
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &sv, 1800000, got, sizeof got, NULL, 0) > 0,
          "ui heartbeat at 1 s");

    /* octopus mirror: 25 ints after the setup array; a non-zero octo re-sends,
       the same octo is quiet, and NULL octo falls back to the zero array. */
    int octo[OCTO_MIRROR_N] = {
        1, 120, 1500, 2000, 3000, 600, 3400, 200, 350, 1, -1,
        0, 0, 2, 0, 0, 0, 30, 50, 1, 10, 20, 30, 40, 60,
    };
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &sv, 1800001, got, sizeof got, octo, OCTO_MIRROR_N) > 0,
          "ui octo present emits");
    CHECK(strstr(got, "\"octo\":[1,120,1500,2000,3000,600,3400,200,350,1,-1,0,0,2,0,0,0,30,50,1,10,20,30,40,60]") != NULL,
          "ui frame carries the non-zero octo array");
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &sv, 1800002, got, sizeof got, octo, OCTO_MIRROR_N) == 0,
          "ui quiet with the same octo");
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &sv, 1800003, got, sizeof got, NULL, 0) > 0,
          "ui octo NULL re-sends the zero array");
    CHECK(strstr(got, "\"octo\":[0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]") != NULL,
          "ui frame carries the zero octo array");

    /* setup view 变化立刻发，并带着 8 项数组；cap 不够不发、不推进状态 */
    setup_view_t v2 = no_setup();
    v2.page = 3; v2.slot = 1; v2.kbd = 2; v2.typed = 1; v2.kb_page = 1; v2.can_undo = 1; v2.st_axis = 2; v2.note_until_ms = 102500u;
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &v2, 1800004, got, sizeof got, octo, OCTO_MIRROR_N) > 0,
          "ui setup change emits");
    CHECK(strstr(got, "\"setup\":[3,1,2,1,1,1,2,102500]") != NULL, "ui frame carries the setup array");
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &v2, 1800005, got, sizeof got, octo, OCTO_MIRROR_N) == 0,
          "ui quiet after setup change");
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &v2, 2800005, got, sizeof got, octo, OCTO_MIRROR_N) > 0,
          "ui heartbeat carries setup");
    char tiny_ui[40] = "x";
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &v2, 3800005, tiny_ui, sizeof tiny_ui, octo, OCTO_MIRROR_N) == 0,
          "ui cap too small");
    CHECK(tiny_ui[0] == 0, "ui cap too small leaves empty");

    /* short octo array: the missing tail pads to zeros, never a truncated line */
    int short_octo[3] = {1, 120, 1500};
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &v2, 3800006, got, sizeof got, short_octo, 3) > 0,
          "ui short octo emits");
    CHECK(strstr(got, "\"octo\":[1,120,1500,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]") != NULL,
          "ui short octo pads the tail to zeros");

    test_sound(&fails);

    /* EVT stream gate: BLE subscriber OR an active Wi-Fi companion link. */
    CHECK(ble_event_stream_on(true, false), "evt gate: BLE only");
    CHECK(ble_event_stream_on(false, true), "evt gate: Wi-Fi only");
    CHECK(ble_event_stream_on(true, true), "evt gate: both");
    CHECK(!ble_event_stream_on(false, false), "evt gate: no transport");

    if (fails) { printf("ble_event_host FAIL (%d)\n", fails); return 1; }
    printf("ble_event_host PASS\n");
    return 0;
}

/* snd cue mirror lines (Task F1): pure formatter, no IDF deps. */
static void test_sound(int *fails) {
    char b[96];
    /* 原调 feed，gain 128 */
    int n = ble_event_sound(b, sizeof b, "feed", 256, 128, false);
    CHECK(strcmp(b, "{\"e\":\"snd\",\"n\":\"feed\",\"p\":256,\"g\":128}\n") == 0, "feed line");
    CHECK(n == (int)strlen(b), "feed line length");
    /* 变调 eat */
    n = ble_event_sound(b, sizeof b, "eat", 320, 51, false);
    CHECK(strcmp(b, "{\"e\":\"snd\",\"n\":\"eat\",\"p\":320,\"g\":51}\n") == 0, "eat line");
    /* stop 行不带 p/g */
    n = ble_event_sound(b, sizeof b, "bubbles_loop", 0, 0, true);
    CHECK(strcmp(b, "{\"e\":\"snd\",\"n\":\"bubbles_loop\",\"stop\":1}\n") == 0, "stop line");
    /* pitch <= 0 回落 256；gain < 0 回落 256；gain == 0 原样写 */
    n = ble_event_sound(b, sizeof b, "plop", 0, -1, false);
    CHECK(strcmp(b, "{\"e\":\"snd\",\"n\":\"plop\",\"p\":256,\"g\":256}\n") == 0, "plop fallback line");
    /* gain == 0 不回落，原样写出 g:0 */
    n = ble_event_sound(b, sizeof b, "feed", 256, 0, false);
    CHECK(strcmp(b, "{\"e\":\"snd\",\"n\":\"feed\",\"p\":256,\"g\":0}\n") == 0, "zero-gain line");
    /* cap 不够：返回 0 且 buf[0] == 0 */
    b[0] = 'x';
    n = ble_event_sound(b, 20, "bubbles_loop", 256, 81, false);
    CHECK(n == 0 && b[0] == '\0', "cap too small");
    /* 非法/空名字：返回 0 */
    CHECK(ble_event_sound(b, sizeof b, "", 256, 256, false) == 0, "empty name");
    CHECK(ble_event_sound(b, sizeof b, "Eat", 256, 256, false) == 0, "upper name");
    CHECK(ble_event_sound(b, sizeof b, "eat now", 256, 256, false) == 0, "space name");
    CHECK(ble_event_sound(b, sizeof b, "abcdefghijklmnopqrstuvwxy", 256, 256, false) == 0, "25-char name");
    CHECK(ble_event_sound(NULL, 96, "feed", 256, 128, false) == 0, "null buf");
}
