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

static char got[BLE_UI_EVENT_CAP];
static int fails;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n  got: \"%s\"\n", (msg), got); fails++; } } while (0)

static setup_view_t no_setup(void) { setup_view_t v; memset(&v, 0, sizeof v); v.page = -1; return v; }

/* Local wrapper: pass NULL octo/breed (board reports none) or mirrors. */
static int ui_step(ble_event_ui_state_t *ui, int sel, int tool, const char *modal,
                   bool pill, bool lock, bool night, const setup_view_t *setup,
                   int64_t now_us, char *buf, int cap, const int *octo, int octo_n,
                   const int *breed, int breed_n) {
    return ble_event_ui_step(ui, sel, tool, modal, pill, lock, night, setup,
                             now_us, buf, cap, octo, octo_n, breed, breed_n);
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
    CHECK(ui_step(&ui, -1, TOOL_HAND, "", false, false, false, &sv, 0, got, sizeof got, NULL, 0, NULL, 0) > 0,
          "ui first frame");
    CHECK(!strcmp(got, "{\"t\":\"ui\",\"sel\":-1,\"tool\":0,\"modal\":\"\",\"pill\":0,\"lock\":0,\"night\":0,\"setup\":[-1,0,0,0,0,0,0,0],\"octo\":[0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0],\"breed\":[0,0,0,0,0,0]}\n"),
          "ui first frame line");
    CHECK(ui_step(&ui, -1, TOOL_HAND, "", false, false, false, &sv, 500000, got, sizeof got, NULL, 0, NULL, 0) == 0,
          "ui quiet before 1 s");
    CHECK(ui_step(&ui, 3, TOOL_HAND, "", false, false, false, &sv, 600000, got, sizeof got, NULL, 0, NULL, 0) > 0,
          "ui card open emits");
    CHECK(strstr(got, "\"sel\":3") != NULL, "ui frame carries sel=3");
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "", false, false, false, &sv, 700000, got, sizeof got, NULL, 0, NULL, 0) > 0,
          "ui tool switch emits");
    CHECK(strstr(got, "\"tool\":1") != NULL, "ui frame carries tool=1");
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &sv, 800000, got, sizeof got, NULL, 0, NULL, 0) > 0,
          "ui modal emits");
    CHECK(strstr(got, "\"modal\":\"give\"") != NULL, "ui frame carries modal give");
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &sv, 1800000, got, sizeof got, NULL, 0, NULL, 0) > 0,
          "ui heartbeat at 1 s");

    /* octopus mirror: 25 ints after the setup array; a non-zero octo re-sends,
       the same octo is quiet, and NULL octo falls back to the zero array. */
    int octo[OCTO_MIRROR_N] = {
        1, 120, 1500, 2000, 3000, 600, 3400, 200, 350, 1, -1,
        0, 0, 2, 0, 0, 0, 30, 50, 1, 10, 20, 30, 40, 60,
    };
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &sv, 1800001, got, sizeof got, octo, OCTO_MIRROR_N, NULL, 0) > 0,
          "ui octo present emits");
    CHECK(strstr(got, "\"octo\":[1,120,1500,2000,3000,600,3400,200,350,1,-1,0,0,2,0,0,0,30,50,1,10,20,30,40,60]") != NULL,
          "ui frame carries the non-zero octo array");
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &sv, 1800002, got, sizeof got, octo, OCTO_MIRROR_N, NULL, 0) == 0,
          "ui quiet with the same octo");
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &sv, 1800003, got, sizeof got, NULL, 0, NULL, 0) > 0,
          "ui octo NULL re-sends the zero array");
    CHECK(strstr(got, "\"octo\":[0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]") != NULL,
          "ui frame carries the zero octo array");

    /* setup view 变化立刻发，并带着 8 项数组；cap 不够不发、不推进状态 */
    setup_view_t v2 = no_setup();
    v2.page = 3; v2.slot = 1; v2.kbd = 2; v2.typed = 1; v2.kb_page = 1; v2.can_undo = 1; v2.st_axis = 2; v2.note_until_ms = 102500u;
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &v2, 1800004, got, sizeof got, octo, OCTO_MIRROR_N, NULL, 0) > 0,
          "ui setup change emits");
    CHECK(strstr(got, "\"setup\":[3,1,2,1,1,1,2,102500]") != NULL, "ui frame carries the setup array");
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &v2, 1800005, got, sizeof got, octo, OCTO_MIRROR_N, NULL, 0) == 0,
          "ui quiet after setup change");
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &v2, 2800005, got, sizeof got, octo, OCTO_MIRROR_N, NULL, 0) > 0,
          "ui heartbeat carries setup");
    char tiny_ui[40] = "x";
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &v2, 3800005, tiny_ui, sizeof tiny_ui, octo, OCTO_MIRROR_N, NULL, 0) == 0,
          "ui cap too small");
    CHECK(tiny_ui[0] == 0, "ui cap too small leaves empty");

    /* short octo array: the missing tail pads to zeros, never a truncated line */
    int short_octo[3] = {1, 120, 1500};
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &v2, 3800006, got, sizeof got, short_octo, 3, NULL, 0) > 0,
          "ui short octo emits");
    CHECK(strstr(got, "\"octo\":[1,120,1500,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]") != NULL,
          "ui short octo pads the tail to zeros");

    /* breed mirror: 6 ints appended after the octo array; order [on,set,a,pa,pb,say]. */
    int breed[BREED_MIRROR_N] = {1, 0, 101, 202, 0, 1};
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &v2, 3800007, got, sizeof got, octo, OCTO_MIRROR_N, breed, BREED_MIRROR_N) > 0,
          "ui breed emits");
    CHECK(strstr(got, "],\"breed\":[1,0,101,202,0,1]}\n") != NULL,
          "ui breed follows the octo array at line end");
    {
        const char *p_octo = strstr(got, "\"octo\":");
        const char *p_breed = strstr(got, "\"breed\":");
        CHECK(p_octo != NULL && p_breed != NULL && p_octo < p_breed,
              "ui octo stays before breed");
    }
    /* same breed within 1 s: quiet; changing one entry (a 101->7) emits at once. */
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &v2, 3800008, got, sizeof got, octo, OCTO_MIRROR_N, breed, BREED_MIRROR_N) == 0,
          "ui quiet with the same breed");
    breed[2] = 7;
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &v2, 3800009, got, sizeof got, octo, OCTO_MIRROR_N, breed, BREED_MIRROR_N) > 0,
          "ui breed change emits");
    CHECK(strstr(got, "],\"breed\":[1,0,7,202,0,1]}\n") != NULL,
          "ui changed breed mirrors a=7");
    /* NULL breed -> all zeros; short array pads the tail to zeros, never truncated. */
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &v2, 3800010, got, sizeof got, octo, OCTO_MIRROR_N, NULL, 0) > 0,
          "ui breed NULL sends the zero array");
    CHECK(strstr(got, "],\"breed\":[0,0,0,0,0,0]}\n") != NULL,
          "ui NULL breed pads all zeros");
    int short_breed[3] = {1, 0, 101};
    CHECK(ui_step(&ui, 3, TOOL_SPONGE, "give", false, false, false, &v2, 3800011, got, sizeof got, octo, OCTO_MIRROR_N, short_breed, 3) > 0,
          "ui short breed emits");
    CHECK(strstr(got, "],\"breed\":[1,0,101,0,0,0]}\n") != NULL,
          "ui short breed pads the tail to zeros");

    /* worst-case line: every int at its widest (INT32_MIN, 11 chars). Measure the
       real length; the line must fit BLE_UI_EVENT_CAP. NOTE: the plan's narrow-uid
       budget was 468 bytes; this all-INT32_MIN adversarial recipe measures 499
       bytes (see report), still under the 512 cap. */
    {
        ble_event_ui_state_t uiw = {0};
        setup_view_t w2 = no_setup();
        w2.note_until_ms = 0xFFFFFFFFu;
        int wocto[OCTO_MIRROR_N];
        int wbreed[BREED_MIRROR_N];
        for (int i = 0; i < OCTO_MIRROR_N; i++) wocto[i] = INT32_MIN;
        for (int i = 0; i < BREED_MIRROR_N; i++) wbreed[i] = INT32_MIN;
        char wbuf[BLE_UI_EVENT_CAP];
        int wlen = ui_step(&uiw, -1, 3, "give", false, false, false, &w2, 0, wbuf, BLE_UI_EVENT_CAP,
                           wocto, OCTO_MIRROR_N, wbreed, BREED_MIRROR_N);
        CHECK(wlen > 0, "worst-case line emits");
        CHECK(wlen == (int)strlen(wbuf), "worst-case line length matches return");
        CHECK(BLE_UI_EVENT_CAP > 468, "cap holds the worst-case line");
        printf("worst-case evt ui line: %d bytes (cap %d)\n", wlen, BLE_UI_EVENT_CAP);
        CHECK(wlen < BLE_UI_EVENT_CAP, "worst-case line fits the cap");
        /* cap one short of the full size still fits the worst-case line; cap 64 overflows. */
        ble_event_ui_state_t uiw2 = {0};
        char wbuf2[BLE_UI_EVENT_CAP - 1];
        int wlen2 = ui_step(&uiw2, -1, 3, "give", false, false, false, &w2, 0, wbuf2, BLE_UI_EVENT_CAP - 1,
                            wocto, OCTO_MIRROR_N, wbreed, BREED_MIRROR_N);
        CHECK(wlen2 > 0 && wlen2 == (int)strlen(wbuf2), "cap-1 still fits worst case");
        ble_event_ui_state_t uiw3 = {0};
        char wbuf3[64];
        wbuf3[0] = 'x';
        int wlen3 = ui_step(&uiw3, -1, 3, "give", false, false, false, &w2, 0, wbuf3, 64,
                            wocto, OCTO_MIRROR_N, wbreed, BREED_MIRROR_N);
        CHECK(wlen3 == 0 && wbuf3[0] == '\0', "cap 64 overflows: empty, no state advance");
    }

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
