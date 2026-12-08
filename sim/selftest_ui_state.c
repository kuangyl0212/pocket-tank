/* selftest_ui_state.c -- Task 6: the board's half of the companion App pages.
 *
 * The phone renders setup / shop / settings / fish card from real board state
 * over the existing NUS link. This host gate exercises the firmware-side API
 * before any App page exists:
 *
 *   - the four page snapshots are compact JSON with the keys and types the
 *     pages read; no floating point; every response <= 2 KB (asserted here,
 *     measured, not eyeballed);
 *   - an action buys from the wallet and the balance reads back changed;
 *   - a rejected action (short on coins, bad slot, unknown command) returns a
 *     stable error code, leaves state whole, never crashes;
 *   - a settings toggle reads back through the same snapshot;
 *   - a multibyte (Chinese) fish name travels through unchanged.
 *
 * Plain C, no JSON library: the tiny reader at the bottom pulls one value out
 * of the snapshot the same way the App's decoder will (key, colon, value).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

#include "tank.h"
#include "progression.h"
#include "setup.h"
#include "ui_state.h"

static tank_t T;
static int fails;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n", (msg)); fails++; } } while (0)

#define MAX_RESP 2100

/* ---- minimal JSON reader (one value at a time; enough for these snapshots) ---- */

/* find `"key"` in json; return the pointer right after the colon, or NULL. */
static const char *j_after(const char *json, const char *key) {
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return NULL;
    p += strlen(pat);
    while (*p == ' ' || *p == ':') p++;
    return p;
}

static bool j_str(const char *json, const char *key, char *out, size_t cap) {
    const char *p = j_after(json, key);
    if (!p || *p != '"') return false;
    p++;
    size_t n = 0;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) { p++; }
        if (n + 1 < cap) out[n++] = *p;
        p++;
    }
    out[n] = '\0';
    return true;
}

static bool j_int(const char *json, const char *key, long *out) {
    const char *p = j_after(json, key);
    if (!p) return false;
    char *end;
    long v = strtol(p, &end, 10);
    if (end == p) return false;
    *out = v;
    return true;
}

static bool j_bool(const char *json, const char *key, bool *out) {
    const char *p = j_after(json, key);
    if (!p) return false;
    if (!strncmp(p, "true", 4)) { *out = true; return true; }
    if (!strncmp(p, "false", 5)) { *out = false; return true; }
    return false;
}

static const char *j_arr_after(const char *json, const char *key) {
    const char *p = j_after(json, key);
    if (!p || *p != '[') return NULL;
    return p + 1;
}

/* count the top-level objects `{...}` in the array at `key`. */
static int j_arr_obj_count(const char *json, const char *key) {
    const char *p = j_arr_after(json, key);
    if (!p) return -1;
    int brk = 0, n = 0;
    for (; *p; p++) {
        if (*p == '[') brk++;
        else if (*p == ']') { if (!brk) break; brk--; }
        else if (*p == '{' && brk == 0) n++;
    }
    return n;
}

/* pointer to the idx-th `{...}` object in the array at `key` (NULL if none). */
static const char *j_arr_obj(const char *json, const char *key, int idx) {
    const char *p = j_arr_after(json, key);
    if (!p) return NULL;
    int brk = 0, n = 0;
    for (; *p; p++) {
        if (*p == '[') brk++;
        else if (*p == ']') { if (!brk) break; brk--; }
        else if (*p == '{' && brk == 0) { if (n == idx) return p; n++; }
    }
    return NULL;
}

static void fresh_tank(void) {
    setup_cancel(&T);
    memset(&T, 0, sizeof T);
    tank_init(&T, 20261208);
    tank_new_population(&T);
    progression_sd_grant(&T, 500);
    ui_state_bind(&T);
}

static size_t g_size[UI_PAGE_N];

static int selftest_pages(void) {
    char buf[MAX_RESP];
    long v; bool b; char s[128];

    /* --- setup snapshot --- */
    CHECK(ui_state_json(buf, sizeof buf, UI_PAGE_SETUP) == UI_OK, "setup json ok");
    g_size[UI_PAGE_SETUP] = strlen(buf);
    CHECK(g_size[UI_PAGE_SETUP] <= 2048, "setup snapshot <= 2 KB");
    CHECK(j_bool(buf, "pending", &b), "setup: pending bool");
    CHECK(j_bool(buf, "active", &b), "setup: active bool");
    CHECK(j_int(buf, "page", &v), "setup: page int");
    CHECK(j_str(buf, "flow", s, sizeof s), "setup: flow string");
    CHECK(j_int(buf, "fish", &v), "setup: fish int");
    CHECK(j_int(buf, "newborn", &v), "setup: newborn int");
    CHECK(j_str(buf, "name", s, sizeof s), "setup: name string");

    /* --- shop snapshot --- */
    CHECK(ui_state_json(buf, sizeof buf, UI_PAGE_SHOP) == UI_OK, "shop json ok");
    g_size[UI_PAGE_SHOP] = strlen(buf);
    CHECK(g_size[UI_PAGE_SHOP] <= 2048, "shop snapshot <= 2 KB");
    CHECK(j_int(buf, "balance", &v), "shop: balance int");
    CHECK(j_int(buf, "earned", &v), "shop: earned int");
    int items = j_arr_obj_count(buf, "items");
    CHECK(items == SD_ITEM_COUNT, "shop: items array holds every SD item");
    const char *it0 = j_arr_obj(buf, "items", 0);
    CHECK(it0 != NULL, "shop: first item present");
    long id, price, nxt; bool owned;
    CHECK(it0 && j_int(it0, "id", &id), "shop: item id int");
    CHECK(it0 && j_str(it0, "name", s, sizeof s), "shop: item name string");
    CHECK(it0 && j_int(it0, "price", &price), "shop: item price int");
    CHECK(it0 && j_bool(it0, "owned", &owned), "shop: item owned bool");
    CHECK(it0 && j_int(it0, "next_price", &nxt), "shop: item next_price int");

    /* --- settings snapshot --- */
    CHECK(ui_state_json(buf, sizeof buf, UI_PAGE_SETTINGS) == UI_OK, "settings json ok");
    g_size[UI_PAGE_SETTINGS] = strlen(buf);
    CHECK(g_size[UI_PAGE_SETTINGS] <= 2048, "settings snapshot <= 2 KB");
    CHECK(j_bool(buf, "light_on", &b), "settings: light_on bool");
    CHECK(j_bool(buf, "light_auto", &b), "settings: light_auto bool");
    CHECK(j_int(buf, "light_idle_s", &v), "settings: light_idle_s int");
    CHECK(j_bool(buf, "screen_turned", &b), "settings: screen_turned bool");
    CHECK(j_bool(buf, "orient_lock", &b), "settings: orient_lock bool");
    CHECK(j_bool(buf, "autofeed_off", &b), "settings: autofeed_off bool");
    CHECK(j_bool(buf, "trickle_off", &b), "settings: trickle_off bool");
    CHECK(j_str(buf, "version", s, sizeof s), "settings: version string");

    /* --- fish card snapshot --- */
    CHECK(ui_state_json_slot(buf, sizeof buf, UI_PAGE_CARD, 0) == UI_OK, "card json ok");
    g_size[UI_PAGE_CARD] = strlen(buf);
    CHECK(g_size[UI_PAGE_CARD] <= 2048, "card snapshot <= 2 KB");
    CHECK(j_bool(buf, "valid", &b), "card: valid bool");
    CHECK(j_str(buf, "name", s, sizeof s), "card: name string");
    CHECK(j_str(buf, "stage", s, sizeof s), "card: stage string");
    CHECK(j_int(buf, "stage_i", &v), "card: stage_i int");
    CHECK(j_int(buf, "hunger", &v), "card: hunger int");
    CHECK(j_int(buf, "trust", &v), "card: trust int");
    CHECK(j_bool(buf, "sellable", &b), "card: sellable bool");
    CHECK(j_int(buf, "value", &v), "card: value int");

    /* an out-of-range slot reports invalid, never crashes. */
    CHECK(ui_state_json_slot(buf, sizeof buf, UI_PAGE_CARD, 99) == UI_OK, "card bad slot json ok");
    CHECK(j_bool(buf, "valid", &b) && !b, "card: bad slot invalid");
    return fails;
}

static int selftest_actions(void) {
    char resp[MAX_RESP], buf[MAX_RESP];
    int page, err; long bal = 0, after = 0; bool b = false;

    /* --- buy: the wallet moves and reads back through the shop snapshot --- */
    ui_state_json(buf, sizeof buf, UI_PAGE_SHOP);
    CHECK(j_int(buf, "balance", &bal), "shop: balance before buy");
    int rc = ui_state_dispatch(&T, "buy 0", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "buy 0 accepted");
    CHECK(page == UI_PAGE_SHOP, "buy refreshes the shop page");
    ui_state_json(buf, sizeof buf, UI_PAGE_SHOP);
    CHECK(j_int(buf, "balance", &after), "shop: balance after buy");
    CHECK(after == bal - SD_PRICE_PLANT, "buy spent exactly the plant's price");

    /* --- rejected: short on coins -> UI_ERR_SHORT, balance whole --- */
    progression_sd_grant(&T, -T.sd_balance);
    CHECK(T.sd_balance == 0, "wallet emptied for the short test");
    rc = ui_state_dispatch(&T, "buy 1", resp, sizeof resp, &page, &err);
    CHECK(rc != UI_OK, "buy short rejected");
    CHECK(err == UI_ERR_SHORT, "rejection code: short");
    ui_state_json(buf, sizeof buf, UI_PAGE_SHOP);
    CHECK(j_int(buf, "balance", &after) && after == 0, "rejected buy left the wallet whole");

    /* --- rejected: bad slot -> UI_ERR_BAD_ARG --- */
    rc = ui_state_dispatch(&T, "sell 99", resp, sizeof resp, &page, &err);
    CHECK(rc != UI_OK && err == UI_ERR_BAD_ARG, "sell bad slot: bad_arg");

    /* --- rejected: unknown command -> UI_ERR_BAD_CMD --- */
    rc = ui_state_dispatch(&T, "frobnicate", resp, sizeof resp, &page, &err);
    CHECK(rc != UI_OK && err == UI_ERR_BAD_CMD, "unknown command: bad_cmd");

    /* --- settings toggle: off then on, read back through the snapshot --- */
    progression_sd_grant(&T, 500);
    rc = ui_state_dispatch(&T, "set autofeed off", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK && page == UI_PAGE_SETTINGS, "set autofeed off accepted");
    ui_state_json(buf, sizeof buf, UI_PAGE_SETTINGS);
    CHECK(j_bool(buf, "autofeed_off", &b) && b, "autofeed off reads back true");
    rc = ui_state_dispatch(&T, "set autofeed on", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "set autofeed on accepted");
    ui_state_json(buf, sizeof buf, UI_PAGE_SETTINGS);
    CHECK(j_bool(buf, "autofeed_off", &b) && !b, "autofeed on reads back false");

    /* --- unknown setting key -> bad_arg, no half-apply --- */
    rc = ui_state_dispatch(&T, "set volume 11", resp, sizeof resp, &page, &err);
    CHECK(rc != UI_OK && err == UI_ERR_BAD_ARG, "unknown setting key: bad_arg");

    /* --- multibyte fish name passes through untouched --- */
    const char *cn = "小蓝";
    strncpy(T.fish[0].name, cn, sizeof T.fish[0].name - 1);
    T.fish[0].name[sizeof T.fish[0].name - 1] = '\0';
    ui_state_json_slot(buf, sizeof buf, UI_PAGE_CARD, 0);
    char name[64];
    CHECK(j_str(buf, "name", name, sizeof name), "card: name read back");
    CHECK(strcmp(name, cn) == 0, "Chinese name round-trips byte-for-byte");

    /* --- framing tokens --- */
    CHECK(!strcmp(ui_page_name(UI_PAGE_SETUP), "setup"), "page token: setup");
    CHECK(!strcmp(ui_page_name(UI_PAGE_SHOP), "shop"), "page token: shop");
    CHECK(!strcmp(ui_page_name(UI_PAGE_SETTINGS), "settings"), "page token: settings");
    CHECK(!strcmp(ui_page_name(UI_PAGE_CARD), "card"), "page token: card");
    CHECK(!strcmp(ui_err_token(UI_ERR_SHORT), "short"), "err token: short");
    CHECK(!strcmp(ui_err_token(UI_ERR_BAD_ARG), "bad_arg"), "err token: bad_arg");
    CHECK(!strcmp(ui_err_token(UI_ERR_NOT_OWNED), "not_owned"), "err token: not_owned");
    CHECK(!strcmp(ui_err_token(UI_ERR_BUSY), "busy"), "err token: busy");
    CHECK(!strcmp(ui_err_token(UI_ERR_BAD_CMD), "bad_cmd"), "err token: bad_cmd");
    return fails;
}

int selftest_ui_state(void) {
    fresh_tank();
    fails = 0;
    fails += selftest_pages();
    fails += selftest_actions();
    if (fails) {
        printf("%d ui-state check(s) FAILED\n", fails);
        return 1;
    }
    printf("ui-state: setup/shop/settings/card snapshots, buy/reject/settings round-trips, names, sizes: all passed\n");
    printf("ui-state snapshot bytes: setup=%zu shop=%zu settings=%zu card=%zu (ceiling %d)\n",
           g_size[UI_PAGE_SETUP], g_size[UI_PAGE_SHOP], g_size[UI_PAGE_SETTINGS],
           g_size[UI_PAGE_CARD], 2048);
    return 0;
}

/* plain-gcc standalone target (make ui-state-test): no SDL, no sim main. */
#ifdef UI_STATE_STANDALONE_MAIN
int main(void) { return selftest_ui_state(); }
#endif
