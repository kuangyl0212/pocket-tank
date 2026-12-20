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
#include "advisor.h"
#include "ui_state.h"
#include "touch_ui.h"
#include "pt_screen.h"
#include "render.h"
#include "octopus.h"

static tank_t T;
static int fails;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n", (msg)); fails++; } } while (0)

/* Bug 4 round 2: frame buffers for the board-vs-mirror pixel parity checks. */
static uint16_t fba[TANK_W * TANK_H], fbb[TANK_W * TANK_H], fbc[TANK_W * TANK_H];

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
    ui_port_remote_reset();
}

static char g_resp[MAX_RESP];
static int  g_page;
static int  d(const char *rest) {            /* the rest of the line, without the leading "ui " */
    int err = UI_OK;
    return ui_state_dispatch(&T, rest, g_resp, sizeof g_resp, &g_page, &err);
}
/* dispatch on an explicit fixture tank (selftest_critter_shelve owns its own tank). */
static int  ds(tank_t *t, const char *rest) {
    int err = UI_OK;
    return ui_state_dispatch(t, rest, g_resp, sizeof g_resp, &g_page, &err);
}

/* a well-formed object snapshot: opens and closes with braces, no leading clip. */
static bool looks_json(const char *s) {
    while (*s == ' ' || *s == '\n') s++;
    if (*s != '{') return false;
    const char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\n')) e--;
    return e > s && e[-1] == '}';
}

static size_t g_size[UI_PAGE_N];

static int selftest_pages(void) {
    int start = fails;
    char buf[MAX_RESP];
    long v; bool b; char s[128];

    /* --- setup snapshot --- */
    CHECK(ui_state_json(buf, sizeof buf, UI_PAGE_SETUP) == UI_OK, "setup json ok");
    CHECK(looks_json(buf), "setup: snapshot is a closed JSON object");
    g_size[UI_PAGE_SETUP] = strlen(buf);
    CHECK(g_size[UI_PAGE_SETUP] <= 2048, "setup snapshot <= 2 KB");
    CHECK(j_bool(buf, "pending", &b), "setup: pending bool");
    CHECK(j_bool(buf, "active", &b), "setup: active bool");
    CHECK(j_int(buf, "page", &v), "setup: page int");
    CHECK(j_str(buf, "flow", s, sizeof s), "setup: flow string");
    CHECK(j_int(buf, "fish", &v), "setup: fish int");
    CHECK(j_int(buf, "newborn", &v), "setup: newborn int");
    CHECK(j_str(buf, "name", s, sizeof s), "setup: name string");
    CHECK(strstr(buf, "\"slot\":") != NULL, "setup: snapshot carries the slot field");
    CHECK(j_int(buf, "slot", &v) && v == 0, "setup: inactive page reports slot 0");

    /* --- shop snapshot --- */
    CHECK(ui_state_json(buf, sizeof buf, UI_PAGE_SHOP) == UI_OK, "shop json ok");
    CHECK(looks_json(buf), "shop: snapshot is a closed JSON object");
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
    CHECK(looks_json(buf), "settings: snapshot is a closed JSON object");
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
    CHECK(looks_json(buf), "card: snapshot is a closed JSON object");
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
    return fails - start;
}

static int selftest_actions(void) {
    int start = fails;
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

    /* --- strict argument parse: garbage must not collapse to 0 --- */
    rc = ui_state_dispatch(&T, "buy xyz", resp, sizeof resp, &page, &err);
    CHECK(rc != UI_OK && err == UI_ERR_BAD_ARG, "buy non-numeric: bad_arg");
    rc = ui_state_dispatch(&T, "sell xyz", resp, sizeof resp, &page, &err);
    CHECK(rc != UI_OK && err == UI_ERR_BAD_ARG, "sell non-numeric: bad_arg");
    rc = ui_state_dispatch(&T, "card xyz", resp, sizeof resp, &page, &err);
    CHECK(rc != UI_OK && err == UI_ERR_BAD_ARG, "card non-numeric: bad_arg");
    rc = ui_state_dispatch(&T, "setup pick xyz", resp, sizeof resp, &page, &err);
    CHECK(rc != UI_OK && err == UI_ERR_BAD_ARG, "pick non-numeric: bad_arg");
    rc = ui_state_dispatch(&T, "setup color xyz", resp, sizeof resp, &page, &err);
    CHECK(rc != UI_OK && err == UI_ERR_BAD_ARG, "color non-numeric: bad_arg");

    /* --- missing required argument -> bad_cmd; malformed value -> bad_arg --- */
    rc = ui_state_dispatch(&T, "set", resp, sizeof resp, &page, &err);
    CHECK(rc != UI_OK && err == UI_ERR_BAD_CMD, "set with no key: bad_cmd");
    rc = ui_state_dispatch(&T, "set light", resp, sizeof resp, &page, &err);
    CHECK(rc != UI_OK && err == UI_ERR_BAD_ARG, "set light with no value: bad_arg");

    /* --- not_owned rejection leaves the wallet whole --- */
    progression_sd_grant(&T, 500);
    long owned_wallet = T.sd_balance;
    rc = ui_state_dispatch(&T, "buy 0", resp, sizeof resp, &page, &err);   /* plant already owned */
    CHECK(rc != UI_OK && err == UI_ERR_NOT_OWNED, "re-buy owned item: not_owned");
    CHECK(T.sd_balance == owned_wallet, "not_owned rejection left the wallet whole");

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
    return fails - start;
}

/* Task 1: shop verbs the App sends remotely - fry offers, the lab and breed
 * unlocks, and the background buy/use. The local panel keeps its own close
 * action; the remote side answers with the refreshed page and an EVT. Tasks 2-5
 * append their own paragraphs to this same function. */
static int selftest_gap_verbs(void) {
    int start = fails;
    fresh_tank();
    long v;

    /* buy fry: 200 from the wallet, one offer sold, a welcome owed */
    T.sd_balance = 500; progression_fry_open(&T);
    CHECK(d("buy fry 0") == UI_OK, "buy fry ok");
    CHECK(j_int(g_resp, "left", &v) && v == 2, "one fry left the counter");
    CHECK(progression_newborn() >= 0, "the welcome is owed");
    CHECK(!strcmp(ui_page_name(g_page), "shop"), "reply which shop");

    /* short: nothing moves */
    T.sd_balance = 100;
    long before = T.sd_balance;
    CHECK(d("buy fry 1") == UI_ERR_SHORT, "fry short");
    CHECK(j_int(g_resp, "left", &v) && v == 2, "counter unchanged");
    CHECK(T.sd_balance == before, "balance unchanged");

    /* unlocks, second attempt refused */
    T.sd_balance = 5000;
    CHECK(d("buy lab") == UI_OK, "lab ok");
    CHECK(!strcmp(ui_page_name(g_page), "shop"), "reply which shop");
    CHECK(d("buy lab") == UI_ERR_NOT_OWNED, "lab twice");
    CHECK(d("buy breed") == UI_OK, "breed ok");
    CHECK(!strcmp(ui_page_name(g_page), "shop"), "reply which shop");

    /* backgrounds */
    CHECK(d("bg buy 1") == UI_OK, "bg buy");
    CHECK(!strcmp(ui_page_name(g_page), "shop"), "reply which shop");
    CHECK(d("bg use 1") == UI_OK, "bg use owned");
    CHECK(!strcmp(ui_page_name(g_page), "shop"), "reply which shop");
    CHECK(d("settings") == UI_OK, "settings ok");
    CHECK(j_int(g_resp, "bg", &v) && v == 1, "bg in use");
    CHECK(d("bg use 2") == UI_ERR_NOT_OWNED, "bg not owned");

    /* the App must never send a catalogue id for the BREED/LAB rows */
    CHECK(d("buy 13") == UI_ERR_BAD_ARG, "buy 13 stays bad_arg");

    /* Task 2: shelve a decoration, sell it back, and open its placement page. */
    T.sd_unlocks |= (1u << 2); progression_buy(&T, 2);        /* the castle */
    CHECK(d("shop shelve 2") == UI_OK, "shelve ok");
    CHECK(!tank_decor_in(&T, 2), "castle is on the shelf");

    CHECK(d("setup begin place 2") == UI_OK, "place ok");
    CHECK(tank_decor_in(&T, 2), "castle is back in the water");
    CHECK(setup_active(), "placement page up");
    CHECK(!strcmp(ui_page_name(g_page), "setup"), "reply which setup");

    long before_bal = T.sd_balance;
    CHECK(d("shop sell 2") == UI_OK, "sell ok");
    CHECK(T.sd_balance > before_bal, "the sale came back");
    CHECK(j_int(g_resp, "balance", &v) && v == T.sd_balance, "and the shop snapshot carries it");
    CHECK(d("shop sell 2") == UI_ERR_NOT_OWNED, "sell twice");

    CHECK(d("shop sell 5") == UI_ERR_NOT_OWNED, "a critter is not sold back");
    CHECK(d("setup begin place 5") == UI_ERR_BAD_ARG, "no placement page for a critter");

    /* Task 3: breed pair / unpair: two fish of ours, the pair price in and back. */
    T.sd_unlocks |= SD_ITEM_BREED;  T.sd_balance = 5000;
    CHECK(d("breed pair 0 1") == UI_OK, "pair ok");
    CHECK(!strcmp(ui_page_name(g_page), "shop"), "reply which shop");
    CHECK(d("breed pair 0 0") == UI_ERR_BAD_ARG, "a fish cannot pair with itself");
    CHECK(d("breed pair 0 9") == UI_ERR_BAD_ARG, "slot past the tank");
    int after_pair = T.sd_balance;
    CHECK(d("breed unpair") == UI_OK, "unpair ok");
    CHECK(!strcmp(ui_page_name(g_page), "shop"), "reply which shop");
    CHECK(T.sd_balance == after_pair + SD_PRICE_PAIR, "the pair price came back");
    CHECK(d("breed unpair") == UI_ERR_BAD_ARG, "nothing to unpair");

    /* reject paths: no unlock, then too little change; both leave the wallet whole. */
    long bal0 = T.sd_balance;
    T.sd_unlocks &= ~SD_ITEM_BREED;
    CHECK(d("breed pair 0 1") == UI_ERR_NOT_OWNED, "breed not owned");
    CHECK(T.sd_balance == bal0, "balance unchanged when not owned");
    T.sd_unlocks |= SD_ITEM_BREED;
    T.sd_balance = 10;
    CHECK(d("breed pair 0 1") == UI_ERR_SHORT, "breed short");
    CHECK(T.sd_balance == 10, "balance unchanged when short");
    T.sd_balance = 5000;  T.sd_unlocks |= SD_ITEM_BREED;

    /* Task 4: growth entries: rename / critrename / about / evolve / lab, plus typed text. */
    /* Review Focus 2: the bare form still starts the first-run wizard */
    CHECK(d("setup begin") == UI_OK, "bare begin");
    CHECK(setup_active() && !setup_is_lab(), "the first-run wizard, not a lab");
    setup_cancel(&T);

    /* rename / about open their page about that fish */
    CHECK(d("setup begin rename 0") == UI_OK, "rename ok");
    CHECK(setup_fish() == 0, "rename is about slot 0");
    CHECK(!strcmp(ui_page_name(g_page), "setup"), "reply which setup");
    setup_cancel(&T);
    CHECK(d("setup begin about 0") == UI_OK, "about ok");
    CHECK(!strcmp(ui_page_name(g_page), "setup"), "reply which setup");
    setup_cancel(&T);

    /* evolve: only the reject form is asserted here (no paragon-ready fish in the
       fixture); the ready path is verified on device in Task 8. */
    CHECK(d("setup begin evolve 0") == UI_ERR_BAD_ARG, "evolve not ready");
    CHECK(!setup_active(), "evolve did not open a page");

    /* the lab needs buying first: the Task 1 buy earlier in this fixture already
       unlocked it, so the not-owned gate is checked with the bit stripped, then
       restored for the open flow. */
    T.sd_unlocks &= ~SD_ITEM_LAB;
    CHECK(d("setup begin lab") == UI_ERR_NOT_OWNED, "lab not owned");
    T.sd_unlocks |= SD_ITEM_LAB;
    CHECK(d("setup begin lab") == UI_OK, "lab opens");
    CHECK(setup_is_lab(), "the lab, not the wizard");
    CHECK(!strcmp(ui_page_name(g_page), "setup"), "reply which setup");
    setup_cancel(&T);

    /* critrename: own the snail, open its name page; an unowned critter refuses. */
    T.sd_unlocks |= SD_ITEM_SNAIL;
    CHECK(d("setup begin critrename 0") == UI_OK, "critrename ok");
    CHECK(setup_crit() == 0, "critrename is about slot 0");
    CHECK(!strcmp(ui_page_name(g_page), "setup"), "reply which setup");
    setup_cancel(&T);
    CHECK(d("setup begin critrename 4") == UI_ERR_NOT_OWNED, "critrename not owned");

    /* text travels whole; spaces and UTF-8 included: the App opens a rename
       name page before typing, so the same flow is set up here. */
    CHECK(d("setup begin rename 0") == UI_OK, "rename open for text");
    CHECK(d("setup text 小 红") == UI_OK, "text ok");
    CHECK(!strcmp(ui_page_name(g_page), "setup"), "reply which setup");
    CHECK(setup_active(), "still on the page it typed into");
    /* read back the persisted name: the whole remainder travels (the core drops
       the ASCII space), so the stored name is 小红, not the first token 小. */
    CHECK(strcmp(T.fish[0].name, "小红") == 0, "whole remainder typed");
    setup_cancel(&T);

    /* Task 5: settings write-back: idle seconds, gfx level, vignette. */
    bool b;
    CHECK(d("set idle 300") == UI_OK, "idle ok");
    CHECK(T.light_idle_s == 300, "the tank took it");
    CHECK(j_int(g_resp, "idle", &v) && v == 300, "and the page reads it back");
    CHECK(d("set idle 2") == UI_ERR_BAD_ARG, "below the floor");
    CHECK(d("set idle 1801") == UI_ERR_BAD_ARG, "above the ceiling");

    CHECK(d("set gfx 2") == UI_OK, "gfx ok");
    CHECK(j_int(g_resp, "gfx", &v) && v == 2, "gfx read back");
    CHECK(d("set gfx 9") == UI_ERR_BAD_ARG, "no level 9");

    CHECK(d("set vig off") == UI_OK, "vig ok");
    CHECK(j_bool(g_resp, "vig", &b) && !b, "vig read back off");
    CHECK(!strcmp(ui_page_name(g_page), "settings"), "reply which settings");

    /* the shop line must still fit after everything above (Review Focus 4) */
    CHECK(ui_state_json(g_resp, sizeof g_resp, UI_PAGE_SHOP) == UI_OK, "shop json ok");
    CHECK(strlen(g_resp) <= 2040, "shop line fits");
    return fails - start;
}

/* R19: a name typed on the phone survives in UTF-8. FISH_NAME_MAX stays 7
 * bytes; whole codepoints only, never half a character; ASCII still lowercases. */
static int selftest_name_utf8(void) {
    int start = fails;
    fresh_tank();
    setup_begin_rename(&T, 0);
    CHECK(setup_active(), "rename page open for the name test");
    int page, err; char resp[MAX_RESP];

    /* (a) a two-CJK name travels through untouched, byte-identical */
    const char *cn = "小蓝";
    CHECK(setup_type_text(&T, cn), "Chinese name accepted");
    CHECK(strcmp(T.fish[0].name, cn) == 0, "Chinese name stored byte-identical");
    CHECK(strlen(T.fish[0].name) == 6, "two CJK chars = 6 bytes");
    CHECK(T.fish[0].name[FISH_NAME_MAX] == '\0', "name NUL-terminated in its 8-byte slot");

    /* the same Chinese name rides the `setup name` dispatch line */
    CHECK(ui_state_dispatch(&T, "setup name 小蓝", resp, sizeof resp, &page, &err) == UI_OK,
          "setup name dispatch accepts Chinese");
    CHECK(strcmp(T.fish[0].name, cn) == 0, "dispatch stored Chinese byte-identical");

    /* (b) ASCII still lowercases (trained-name tables and saves rely on it) */
    CHECK(setup_type_text(&T, "MIRA"), "uppercase ASCII accepted");
    CHECK(strcmp(T.fish[0].name, "mira") == 0, "uppercase ASCII lowercases");
    CHECK(setup_type_text(&T, "mira"), "lowercase ASCII accepted");
    CHECK(strcmp(T.fish[0].name, "mira") == 0, "lowercase ASCII kept");

    /* (c) four CJK chars truncate at a codepoint boundary: two whole chars, 6 B */
    const char *four = "小蓝小鱼";
    CHECK(setup_type_text(&T, four), "four-CJK name accepted");
    CHECK(strlen(T.fish[0].name) <= FISH_NAME_MAX, "stored name <= 7 bytes");
    CHECK(strcmp(T.fish[0].name, "小蓝") == 0, "truncated to whole CJK chars, no half codepoint");

    /* (d) a pure-ASCII 8-char name truncates to 7 bytes */
    CHECK(setup_type_text(&T, "abcdefgh"), "8-char ASCII accepted");
    CHECK(strlen(T.fish[0].name) == 7, "ASCII truncated to 7 bytes");
    CHECK(strcmp(T.fish[0].name, "abcdefg") == 0, "ASCII keeps the first seven");

    /* (e) empty / blank still reject, nothing written */
    CHECK(!setup_type_text(&T, ""), "empty name rejected");
    CHECK(!setup_type_text(&T, "   "), "blank name rejected");

    setup_cancel(&T);
    return fails - start;
}

/* Companion App gesture verb contract (Task F2 regression).
 *
 * The phone's tank view streams the raw finger as four NUS lines:
 *   `ui press <x> <y>`, `ui drag <x> <y>`, `ui release <x> <y>`,
 *   `ui tap <x> <y>` (panel integers 0..239). The board must treat each as a
 *   touch on the live tank - never answer `bad_cmd` - and press / drag /
 *   release must land on the touch port as a down / move / lift sequence.
 * Coordinate clamping stays on the App side: an out-of-range coordinate is a
 *   `bad_arg` here, not a silently clamped tap. */
static int selftest_companion_gestures(void) {
    int start = fails;
    fresh_tank();
    char resp[MAX_RESP];
    int page, err;

    /* (a) the four lines the App really sends are recognized as touch verbs,
     * not rejected as an unknown command. */
    const char *verbs[][2] = {
        {"press 120 120",   "press"},
        {"drag 121 140",    "drag"},
        {"release 121 150", "release"},
        {"tap 120 120",     "tap"},
    };
    for (size_t k = 0; k < sizeof verbs / sizeof verbs[0]; k++) {
        int rc = ui_state_dispatch(&T, verbs[k][0], resp, sizeof resp, &page, &err);
        CHECK(rc != UI_ERR_BAD_CMD && err != UI_ERR_BAD_CMD,
              "gesture verb accepted (not bad_cmd)");
        CHECK(page == UI_PAGE_TANK, "gesture verb targets the tank page");
    }

    /* (b) the press / drag / release stroke reaches the engine in order:
     * press marks the finger down, drag keeps the stroke on the glass, the
     * lift leaves no stuck hold or drag. */
    fresh_tank();
    int rc = ui_state_dispatch(&T, "press 120 120", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "press 120,120 accepted");
    CHECK(T.press_known, "press fed tank_touch_press: press_known set");
    rc = ui_state_dispatch(&T, "drag 121 140", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "drag 121,140 accepted");
    CHECK(T.drag_active, "drag fed tank_touch_drag: drag_active set");
    rc = ui_state_dispatch(&T, "release 121 150", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "release 121,150 accepted");
    tank_tick(&T, 1.0f / 30.0f, advisor_rules);
    CHECK(!T.hold_active && !T.drag_active, "lift leaves no stuck press");

    /* (c) out-of-range coordinates stay bad_arg: clamping is the App's job. */
    rc = ui_state_dispatch(&T, "tap 240 0", resp, sizeof resp, &page, &err);
    CHECK(rc != UI_OK && err == UI_ERR_BAD_ARG, "tap x=240: bad_arg");
    rc = ui_state_dispatch(&T, "tap -1 0", resp, sizeof resp, &page, &err);
    CHECK(rc != UI_OK && err == UI_ERR_BAD_ARG, "tap x=-1: bad_arg");
    return fails - start;
}

/* Item 1: a tap from the phone (`ui touch <x> <y>`) reaches the live tank.
 * Panel 0..239 -> square world via pt_panel_to_world; one press held a single
 * frame, then released; bad coordinates are bad_arg. */
static int selftest_touch(void) {
    int start = fails;
    fresh_tank();
    int page, err; char resp[MAX_RESP];

    /* (a) an interior panel point lands at the world point the port helper gives */
    int ex, ey;
    CHECK(pt_panel_to_world(10, 20, &ex, &ey), "panel 10,20 maps inside the glass");
    int rc = ui_state_dispatch(&T, "touch 10 20", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "touch 10 20 accepted");
    CHECK(page == UI_PAGE_TANK, "touch targets the tank page");
    CHECK((int)T.tap_x == ex && (int)T.tap_y == ey, "tap landed at the mapped world point");

    /* (b) corners: 0,0 -> world 0,0; 239,239 -> the clamped max world point */
    int e0x, e0y, e1x, e1y;
    CHECK(pt_panel_to_world(0, 0, &e0x, &e0y), "panel 0,0 maps inside the glass");
    CHECK(e0x == 0 && e0y == 0, "panel 0,0 maps to world 0,0");
    CHECK(pt_panel_to_world(239, 239, &e1x, &e1y), "panel 239,239 maps inside the glass");
    CHECK(e1x >= 0 && e1x < PT_WORLD_W && e1y >= 0 && e1y < PT_WORLD_H,
          "corner maps inside the clamped world bounds");
    /* the bottom-right corner registers a tap at the helper's own point */
    rc = ui_state_dispatch(&T, "touch 239 239", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "touch 239,239 accepted");
    CHECK((int)T.tap_x == e1x && (int)T.tap_y == e1y, "corner tap landed at the max world point");
    /* the top-left corner is a surface point: accepted, never a stuck press */
    rc = ui_state_dispatch(&T, "touch 0 0", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "touch 0,0 accepted");

    /* (c) out-of-range / non-numeric / missing operand -> bad_arg */
    rc = ui_state_dispatch(&T, "touch 300 5", resp, sizeof resp, &page, &err);
    CHECK(rc != UI_OK && err == UI_ERR_BAD_ARG, "touch out of range: bad_arg");
    rc = ui_state_dispatch(&T, "touch x 5", resp, sizeof resp, &page, &err);
    CHECK(rc != UI_OK && err == UI_ERR_BAD_ARG, "touch non-numeric x: bad_arg");
    rc = ui_state_dispatch(&T, "touch 5", resp, sizeof resp, &page, &err);
    CHECK(rc != UI_OK && err == UI_ERR_BAD_ARG, "touch missing y: bad_arg");

    /* (d) the press releases after the next tick: the tank is not stuck pressed */
    fresh_tank();
    rc = ui_state_dispatch(&T, "touch 100 120", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "touch before the release check accepted");
    CHECK(T.drag_active, "the synthetic press holds a frame before release");
    tank_tick(&T, 1.0f / 30.0f, advisor_rules);
    CHECK(!T.hold_active && !T.drag_active, "press released after the next tick");
    return fails - start;
}

/* The synthetic-finger verbs and the explicit card verb (Task F1). Press / drag /
 * release keep the finger down between verbs; `tap` is one quick press+release;
 * `knock` reaches the water only; `card` answers card buttons and reports a hit
 * or `no_hit`; `tool` picks up / puts back a tool through the shared TOOL_* enum. */
static int selftest_touch_verbs(void) {
    int start = fails;
    char resp[MAX_RESP], cmd[32];
    int page, err;

    /* --- tool verb: the shared TOOL_HAND / TOOL_SPONGE / TOOL_SCISSORS enum --- */
    fresh_tank();
    int rc = ui_state_dispatch(&T, "tool sponge", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK && T.tool == TOOL_SPONGE, "tool sponge: sponge in hand");
    rc = ui_state_dispatch(&T, "tool scissors", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK && T.tool == TOOL_SCISSORS, "tool scissors: scissors in hand");
    rc = ui_state_dispatch(&T, "tool hand", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK && T.tool == TOOL_HAND, "tool hand: bare hands again");
    rc = ui_state_dispatch(&T, "tool breed", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK && T.tool == TOOL_BREED, "tool breed: breeding tool in hand");
    CHECK(!render_breed_card_up(), "tool breed: no pair card up without a pair");
    rc = ui_state_dispatch(&T, "tool", resp, sizeof resp, &page, &err);
    CHECK(rc != UI_OK && err == UI_ERR_BAD_ARG, "tool with no operand: bad_arg");

    /* --- `tool breed` then `ui tap`: the synthetic press+release reaches the
     * breed branch through the common core (the `ui tap` synthesized path) --- */
    fresh_tank();
    T.n_fish = 1; T.fish[0].x = 120.0f; T.fish[0].y = 150.0f; T.fish[0].away = false;
    T.fish[0].uid = 101; T.fish[0].stage = STAGE_ADULT;
    rc = ui_state_dispatch(&T, "tool breed", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK && T.tool == TOOL_BREED, "breed tool picked up for the tap path");
    int bpx, bpy; pt_world_to_panel(120.0f, 150.0f, &bpx, &bpy);
    snprintf(cmd, sizeof cmd, "tap %d %d", bpx, bpy);
    rc = ui_state_dispatch(&T, cmd, resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "breed tap accepted");
    long breed_act = -1;
    CHECK(j_int(resp, "act", &breed_act), "breed tap reply carries an act code");
    CHECK(breed_act == TOUCH_UI_BREED, "breed tap reports the BREED action");
    CHECK(ui_port_selected_card() == -1, "breed tap: no card selected");

    /* --- `card` verb: a miss reports no_hit; a chip DONE reports a hit --- */
    fresh_tank();
    T.n_fish = 0;                                   /* no fish card owns the glass */
    rc = ui_state_dispatch(&T, "card 120 120", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "card miss accepted");
    long hit = 1;
    CHECK(j_int(resp, "hit", &hit) && hit == 0, "card miss: hit=0");
    char tok[32];
    CHECK(j_str(resp, "r", tok, sizeof tok) && !strcmp(tok, "no_hit"), "card miss: r=no_hit");

    T.tool = TOOL_SPONGE;
    int cpx, cpy; pt_world_to_panel(5, 5, &cpx, &cpy);
    snprintf(cmd, sizeof cmd, "card %d %d", cpx, cpy);
    rc = ui_state_dispatch(&T, cmd, resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "card chip hit accepted");
    CHECK(j_int(resp, "hit", &hit) && hit == 1, "card hit: hit=1");
    long act = 0;
    CHECK(j_int(resp, "act", &act) && act > 0, "card hit: carries an action code");
    CHECK(j_str(resp, "btn", tok, sizeof tok) && !strcmp(tok, "tool"), "card hit: btn=tool");
    CHECK(T.tool == TOOL_HAND, "the chip DONE put the tool back");

    /* --- knock reaches the water tap at the mapped point --- */
    int ex, ey;
    pt_panel_to_world(60, 60, &ex, &ey);
    rc = ui_state_dispatch(&T, "knock 60 60", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK && (int)T.tap_x == ex && (int)T.tap_y == ey, "knock lands at the mapped point");

    /* --- press / drag / release lifecycle; a drag with no finger down is refused --- */
    rc = ui_state_dispatch(&T, "press 100 100", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "press accepted");
    rc = ui_state_dispatch(&T, "drag 110 100", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "drag accepted");
    rc = ui_state_dispatch(&T, "release 110 100", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "release accepted");
    rc = ui_state_dispatch(&T, "drag 110 100", resp, sizeof resp, &page, &err);
    CHECK(rc != UI_OK, "drag with no finger down rejected");
    rc = ui_state_dispatch(&T, "release 110 100", resp, sizeof resp, &page, &err);
    CHECK(rc != UI_OK, "release with no finger down rejected");

    /* --- I2: a dropped link's held finger drops on reset; reconnect taps work --- */
    ui_port_remote_reset();
    CHECK(ui_port_selected_card() == -1, "remote reset clears the selected card");
    CHECK(ui_port_take_action() == TOUCH_UI_NONE, "remote reset clears the pending action");

    /* --- a card up: tapping the fish opens it; the drag stroke stays off the
     * water while the card owns the glass (the core holds the dismissal parity) --- */
    fresh_tank();
    T.n_fish = 1; T.fish[0].x = 120.0f; T.fish[0].y = 150.0f; T.fish[0].away = false;
    int fpx, fpy; pt_world_to_panel(120, 150, &fpx, &fpy);
    snprintf(cmd, sizeof cmd, "tap %d %d", fpx, fpy);
    rc = ui_state_dispatch(&T, cmd, resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "tap on the fish accepted");
    long tap_act = -1;
    CHECK(j_int(resp, "act", &tap_act), "tap reply carries an act code");
    CHECK(tap_act == TOUCH_UI_CARD_OPEN, "tap on the fish reports CARD_OPEN");
    CHECK(ui_port_selected_card() == 0, "tap on the fish opens its card");
    ui_state_dispatch(&T, "press 120 150", resp, sizeof resp, &page, &err);
    ui_state_dispatch(&T, "drag 60 60", resp, sizeof resp, &page, &err);
    CHECK(ui_port_selected_card() == 0, "drag with a card up keeps the card open");
    ui_state_dispatch(&T, "release 60 60", resp, sizeof resp, &page, &err);

    /* --- strict coordinate parse across the finger verbs --- */
    const char *bad[][2] = {
        {"tap 300 5", "tap out of range x"},  {"tap -1 5", "tap negative x"},
        {"tap x 5", "tap non-numeric"},       {"tap 5", "tap missing y"},
        {"card 240 5", "card out of range x"}, {"press 5", "press missing y"},
        {"drag x y", "drag non-numeric"},     {"knock 5 300", "knock out of range y"},
    };
    for (size_t k = 0; k < sizeof bad / sizeof bad[0]; k++) {
        rc = ui_state_dispatch(&T, bad[k][0], resp, sizeof resp, &page, &err);
        CHECK(rc != UI_OK && err == UI_ERR_BAD_ARG, bad[k][1]);
    }
    return fails - start;
}

/* Task 7: the App owns gesture grouping; the board executes one click per line.
 * Three remote taps must move neither the light nor the spook - no local
 * multi-tap judgement here. `ui light` settles the light; `ui startle x y`
 * spooks the school at the mapped point. */
/* Review Focus 2 (the reachability floor): with a card up, a tap on the blank
 * glass still reaches the board as `ui tap` and must close the card. The phone
 * sends the tap, the board owns the verdict - this pins the verb path
 * (press + release through touch_ui_end), not just touch_ui_tap directly. */
static int selftest_card_blank_tap(void) {
    int start = fails;
    fresh_tank();
    ui_port_remote_reset();
    char cmd[24], resp[MAX_RESP];
    int page, err;

    T.n_fish = 1; T.fish[0].x = 120.0f; T.fish[0].y = 150.0f; T.fish[0].away = false;
    int fx, fy; pt_world_to_panel(120.0f, 150.0f, &fx, &fy);
    snprintf(cmd, sizeof cmd, "tap %d %d", fx, fy);
    ui_state_dispatch(&T, cmd, resp, sizeof resp, &page, &err);
    CHECK(ui_port_selected_card() == 0, "blank-tap: the fish card is up");

    /* (300,100) in world sits outside the card box (x 2..150) and off the surface */
    int bx, by; pt_world_to_panel(300.0f, 100.0f, &bx, &by);
    snprintf(cmd, sizeof cmd, "tap %d %d", bx, by);
    int rc = ui_state_dispatch(&T, cmd, resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "blank-tap: accepted");
    long act = -1;
    CHECK(j_int(resp, "act", &act), "blank-tap: reply carries an act");
    CHECK(act == TOUCH_UI_CARD_CLOSE, "blank-tap: CARD_CLOSE reported");
    CHECK(ui_port_selected_card() == -1, "blank-tap: the card closed");
    return fails - start;
}

static int selftest_light_startle(void) {
    int start = fails;
    fresh_tank();
    char resp[MAX_RESP], cmd[24];
    int page, err;

    /* (a) three single remote taps: no light flip, no startle, no burst count */
    bool lit0 = T.night;
    for (int i = 0; i < 3; i++) tank_touch_tap_once(&T, 200, 200);
    for (int i = 0; i < 60; i++) tank_tick(&T, 1.0f / 60.0f, advisor_rules);
    CHECK(T.night == lit0, "three single taps did not move the light");
    CHECK(!T.startled, "three single taps did not startle on their own");
    CHECK(T.tap_count == 0, "remote taps do not enter the burst count");

    /* (b) `ui light` settles the light the other way */
    int rc = ui_state_dispatch(&T, "light", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "ui light accepted");
    CHECK(page == UI_PAGE_TANK, "ui light targets the tank page");
    for (int i = 0; i < 60; i++) tank_tick(&T, 1.0f / 60.0f, advisor_rules);
    CHECK(T.night != lit0, "ui light settled the light");

    /* (c) `ui startle 120 120` spooks the school at the mapped point */
    fresh_tank();
    rc = ui_state_dispatch(&T, "startle 120 120", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "ui startle accepted");
    CHECK(T.startled, "ui startle startled the school");

    /* (d) 卡开着：两条显式动词都该被吞 */
    fresh_tank();
    ui_port_remote_reset();
    T.n_fish = 1; T.fish[0].x = 120.0f; T.fish[0].y = 150.0f; T.fish[0].away = false;
    int fpx, fpy; pt_world_to_panel(120.0f, 150.0f, &fpx, &fpy);
    snprintf(cmd, sizeof cmd, "tap %d %d", fpx, fpy);
    ui_state_dispatch(&T, cmd, resp, sizeof resp, &page, &err);
    CHECK(ui_port_selected_card() == 0, "牌已开");
    bool off0 = T.light_manual_off;
    rc = ui_state_dispatch(&T, "light", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "卡开着时 light 不是错误");
    long ign = 0;
    CHECK(j_int(resp, "ignored", &ign) && ign == 1, "卡开着时 light 回 ignored");
    CHECK(T.light_manual_off == off0, "卡开着时灯不动");
    rc = ui_state_dispatch(&T, "startle 120 120", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "卡开着时 startle 不是错误");
    CHECK(!T.startled, "卡开着时鱼不惊");

    /* (e) 工具在手：同样两条 */
    fresh_tank();
    ui_port_remote_reset();
    ui_state_dispatch(&T, "tool sponge", resp, sizeof resp, &page, &err);
    off0 = T.light_manual_off;
    ui_state_dispatch(&T, "light", resp, sizeof resp, &page, &err);
    CHECK(T.light_manual_off == off0, "工具在手时灯不动");
    ui_state_dispatch(&T, "startle 120 120", resp, sizeof resp, &page, &err);
    CHECK(!T.startled, "工具在手时鱼不惊");

    /* (f) 守卫会撤：裸玻璃两条都要回来 */
    fresh_tank();
    ui_port_remote_reset();
    off0 = T.light_manual_off;
    ui_state_dispatch(&T, "light", resp, sizeof resp, &page, &err);
    CHECK(T.light_manual_off != off0, "裸玻璃 light 照样翻");
    ui_state_dispatch(&T, "startle 120 120", resp, sizeof resp, &page, &err);
    CHECK(T.startled, "裸玻璃 startle 照样惊");
    return fails - start;
}

/* Task 3: while a setup page is up, the remote finger verbs route to
 * setup_touch(); a link drop cancels the held finger; light / startle are
 * swallowed during setup. */
static int selftest_setup_remote_finger(void) {
    int start = fails;
    static tank_t S;
    char resp[2048]; char cmd[64];
    int page, err;
    tank_init(&S, 20261217u);
    while (S.n_fish < 2) if (tank_add_fish(&S, 0, 1) < 0) break;
    ui_state_dispatch(&S, "setup begin", resp, sizeof resp, &page, &err);
    CHECK(setup_active() && setup_page() == SETUP_PG_WELCOME, "setup finger begins on WELCOME");

    /* WELCOME's one button (foot centre) and the editor pages' top-right NEXT */
    int mid_px, mid_py, top_px, top_py;
    pt_world_to_panel(PAGE_X + SETUP_MID_X + SETUP_BTN_W / 2, PAGE_Y + SETUP_BTN_Y + SETUP_BTN_H / 2, &mid_px, &mid_py);
    pt_world_to_panel(PAGE_X + SETUP_TOP_NEXT_X + SETUP_TOP_BTN_W / 2, PAGE_Y + SETUP_TOP_BTN_Y + SETUP_BTN_H / 2, &top_px, &top_py);

    /* a press left down across a link reset must not wedge the next touch */
    ui_state_dispatch(&S, "press 120 120", resp, sizeof resp, &page, &err);
    ui_port_remote_reset();

    /* a quick tap is press then tap (the App's order) */
    snprintf(cmd, sizeof cmd, "press %d %d", mid_px, mid_py);
    ui_state_dispatch(&S, cmd, resp, sizeof resp, &page, &err);
    snprintf(cmd, sizeof cmd, "tap %d %d", mid_px, mid_py);
    ui_state_dispatch(&S, cmd, resp, sizeof resp, &page, &err);
    CHECK(setup_page() == SETUP_PG_BODY_A, "setup finger: reset cancels the held press; press+tap drives NEXT");

    /* editor pages advance with the top-right NEXT (press + release path). A
     * few frames elapse between the two taps: the doubled-tap step guard only
     * spends a rapid double within TAP_W_S (0.2 s) of the last step. */
    S.clock += 0.3;
    snprintf(cmd, sizeof cmd, "press %d %d", top_px, top_py);
    ui_state_dispatch(&S, cmd, resp, sizeof resp, &page, &err);
    snprintf(cmd, sizeof cmd, "release %d %d", top_px, top_py);
    ui_state_dispatch(&S, cmd, resp, sizeof resp, &page, &err);
    CHECK(setup_page() == SETUP_PG_FINS_A, "setup finger: press+release advances the editor");

    ui_state_dispatch(&S, "light", resp, sizeof resp, &page, &err);
    CHECK(strstr(resp, "\"ignored\":1") != NULL, "setup finger: light ignored during setup");
    ui_state_dispatch(&S, "startle 120 120", resp, sizeof resp, &page, &err);
    CHECK(strstr(resp, "\"ignored\":1") != NULL, "setup finger: startle ignored during setup");

    /* --- post-setup: taps revert to the water/tool page; no setup state leaks across --- */

    /* (a) a finger held across an external exit: setup_cancel while the press is
     * conceptually still down. The next inactive-page press must not leave a stale
     * setup flag that diverts the following release into the setup branch. */
    ui_state_dispatch(&S, "press 120 120", resp, sizeof resp, &page, &err);   /* setup finger down */
    setup_cancel(&S);                                                          /* external exit, held */
    ui_state_dispatch(&S, "press 120 120", resp, sizeof resp, &page, &err);   /* inactive page: water press */
    CHECK(S.press_known, "post-cancel: water press reaches the engine");
    ui_state_dispatch(&S, "release 120 120", resp, sizeof resp, &page, &err);
    /* the release must clear the finger: a further drag is rejected, not fed to a stuck press */
    int rc = ui_state_dispatch(&S, "drag 121 130", resp, sizeof resp, &page, &err);
    CHECK(rc != UI_OK && !S.drag_active, "post-cancel: release clears the finger; no stuck drag");

    /* (b) a plain blank tap after cancel goes to the water tap, not the setup path */
    int wx, wy; pt_panel_to_world(120, 120, &wx, &wy);
    ui_state_dispatch(&S, "tap 120 120", resp, sizeof resp, &page, &err);
    CHECK((int)S.tap_x == wx && (int)S.tap_y == wy, "post-cancel: blank tap reaches the water tap");

    return fails - start;
}

/* One quick tap over the remote seam: `ui press` then `ui tap` at the same panel point, exactly the
   phone's gesture (touch_port_stub.c). Returns the dispatch err code. */
static int finger_tap(tank_t *t, int px, int py, char *resp, size_t cap, int *page, int *err) {
    char cmd[64];
    int rc;
    snprintf(cmd, sizeof cmd, "press %d %d", px, py);
    rc = ui_state_dispatch(t, cmd, resp, cap, page, err);
    if (rc != UI_OK) return rc;
    snprintf(cmd, sizeof cmd, "tap %d %d", px, py);
    return ui_state_dispatch(t, cmd, resp, cap, page, err);
}

/* THE LAB'S TUBE PAGE through the App's own finger (2026-12-19, round 4): the phone's quick tap is
   `ui press` then `ui tap` at the same point. POUR IT IN must drop the fry into the tank and BACK must
   walk to the NAME page. Reject branches (short / full) leave the fry in the tube and the lab up; BACK
   still walks to NAME either way. */
static int selftest_lab_tube_finger(void) {
    int start = fails;
    static tank_t S;
    char resp[2048];
    int page, err, px, py;

    tank_init(&S, 20261219u);
    while (S.n_fish < 2) if (tank_add_fish(&S, 0, 1) < 0) break;
    S.sd_unlocks |= SD_ITEM_LAB;
    S.sd_balance = 5000;
    progression_newborn_done(&S);
    S.clock = 100.0;
    ui_state_bind(&S);
    ui_port_remote_reset();
    setup_cancel(&S);

    CHECK(ui_state_dispatch(&S, "setup begin lab", resp, sizeof resp, &page, &err) == UI_OK, "lab opens");
    CHECK(setup_is_lab() && setup_page() == SETUP_PG_LAB_BODY, "lab opens on BODY");

    /* The lab walks BODY -> FINS -> COLORS -> NAME -> TUBE on NEXT, over the command seam. */
    int want[5] = { SETUP_PG_LAB_BODY, SETUP_PG_LAB_FINS, SETUP_PG_LAB_COLORS, SETUP_PG_LAB_NAME, SETUP_PG_LAB_TUBE };
    for (int k = 0; k < 5; k++) {
        CHECK(setup_page() == want[k], "lab pages walk BODY -> FINS -> COLORS -> NAME -> TUBE");
        if (k < 4) CHECK(ui_state_dispatch(&S, "setup next", resp, sizeof resp, &page, &err) == UI_OK, "lab NEXT advances");
    }
    CHECK(setup_page() == SETUP_PG_LAB_TUBE, "at TUBE");
    CHECK(progression_lab_why(&S) == LAB_OK, "the tube button is live (LAB_OK)");

    /* POUR: drops the fry into the tank and closes the lab. */
    pt_world_to_panel(PAGE_X + SETUP_LAB_BTN_X + SETUP_LAB_BTN_W / 2, PAGE_Y + SETUP_LAB_BTN_Y + SETUP_BTN_H / 2, &px, &py);
    S.clock += 1.0;
    CHECK(finger_tap(&S, px, py, resp, sizeof resp, &page, &err) == UI_OK, "tap on POUR accepted");
    CHECK(!setup_active(), "POUR closes the lab");
    CHECK(S.n_fish == 3, "POUR drops the fry into the tank");

    /* BACK on the tube page: the same finger, to the NAME page. */
    ui_state_bind(&S);
    ui_port_remote_reset();
    setup_cancel(&S);
    CHECK(ui_state_dispatch(&S, "setup begin lab", resp, sizeof resp, &page, &err) == UI_OK, "lab opens again");
    setup_lab_goto(&S, SETUP_PG_LAB_TUBE);
    pt_world_to_panel(PAGE_X + LAB_L + SETUP_LAB_BACK_W / 2, PAGE_Y + SETUP_LAB_BACK_Y + SETUP_BTN_H / 2, &px, &py);
    S.clock += 1.0;
    CHECK(finger_tap(&S, px, py, resp, sizeof resp, &page, &err) == UI_OK, "tap on BACK accepted");
    CHECK(setup_active() && setup_is_lab() && setup_page() == SETUP_PG_LAB_NAME, "BACK on the tube lands on NAME");

    /* Reject: short on sand dollars. POUR refuses silently - no fry added, the lab stays up; the tube
       word would say NEEDS, and BACK still walks to NAME. */
    setup_cancel(&S);
    tank_init(&S, 20261219u);
    while (S.n_fish < 2) if (tank_add_fish(&S, 0, 1) < 0) break;
    S.sd_unlocks |= SD_ITEM_LAB;
    S.sd_balance = 0;
    progression_newborn_done(&S);
    S.clock = 100.0;
    ui_state_bind(&S);
    ui_port_remote_reset();
    CHECK(ui_state_dispatch(&S, "setup begin lab", resp, sizeof resp, &page, &err) == UI_OK, "lab opens (short)");
    CHECK(progression_lab_why(&S) == LAB_SHORT, "short wallet reads LAB_SHORT");
    setup_lab_goto(&S, SETUP_PG_LAB_TUBE);
    int n0 = S.n_fish;
    pt_world_to_panel(PAGE_X + SETUP_LAB_BTN_X + SETUP_LAB_BTN_W / 2, PAGE_Y + SETUP_LAB_BTN_Y + SETUP_BTN_H / 2, &px, &py);
    S.clock += 1.0;
    CHECK(finger_tap(&S, px, py, resp, sizeof resp, &page, &err) == UI_OK, "tap on POUR accepted (short)");
    CHECK(setup_active() && setup_is_lab(), "SHORT keeps the lab up");
    CHECK(S.n_fish == n0, "SHORT adds no fry");
    pt_world_to_panel(PAGE_X + LAB_L + SETUP_LAB_BACK_W / 2, PAGE_Y + SETUP_LAB_BACK_Y + SETUP_BTN_H / 2, &px, &py);
    S.clock += 1.0;
    CHECK(finger_tap(&S, px, py, resp, sizeof resp, &page, &err) == UI_OK, "tap on BACK accepted (short)");
    CHECK(setup_active() && setup_is_lab() && setup_page() == SETUP_PG_LAB_NAME, "BACK still walks to NAME on SHORT");

    /* Reject: a welcome owed (a just-bought fry still waits for its birth flow). The same rule as SHORT:
       POUR refuses and adds no fry; BACK still walks to NAME. */
    setup_cancel(&S);
    tank_init(&S, 20261219u);
    while (S.n_fish < 2) if (tank_add_fish(&S, 0, 1) < 0) break;
    S.sd_unlocks |= SD_ITEM_LAB;
    S.sd_balance = 5000;
    progression_newborn_done(&S);
    progression_fry_open(&S);
    progression_fry_roll(&S);
    CHECK(progression_buy_fry(&S, 0), "a fry is bought: a welcome is owed");
    CHECK(progression_newborn() >= 0, "newborn slot is set");
    S.clock = 100.0;
    ui_state_bind(&S);
    ui_port_remote_reset();
    CHECK(ui_state_dispatch(&S, "setup begin lab", resp, sizeof resp, &page, &err) == UI_OK, "lab opens (welcome)");
    CHECK(progression_lab_why(&S) == LAB_WELCOME, "welcome owed reads LAB_WELCOME");
    setup_lab_goto(&S, SETUP_PG_LAB_TUBE);
    int n1 = S.n_fish;
    pt_world_to_panel(PAGE_X + SETUP_LAB_BTN_X + SETUP_LAB_BTN_W / 2, PAGE_Y + SETUP_LAB_BTN_Y + SETUP_BTN_H / 2, &px, &py);
    S.clock += 1.0;
    CHECK(finger_tap(&S, px, py, resp, sizeof resp, &page, &err) == UI_OK, "tap on POUR accepted (welcome)");
    CHECK(setup_active() && setup_is_lab(), "WELCOME keeps the lab up");
    CHECK(S.n_fish == n1, "WELCOME adds no fry");
    pt_world_to_panel(PAGE_X + LAB_L + SETUP_LAB_BACK_W / 2, PAGE_Y + SETUP_LAB_BACK_Y + SETUP_BTN_H / 2, &px, &py);
    S.clock += 1.0;
    CHECK(finger_tap(&S, px, py, resp, sizeof resp, &page, &err) == UI_OK, "tap on BACK accepted (welcome)");
    CHECK(setup_active() && setup_is_lab() && setup_page() == SETUP_PG_LAB_NAME, "BACK still walks to NAME on WELCOME");
    progression_newborn_done(&S);

    /* Reject: the tank is at the keeper's cap (five fish). The lab still opens to say TANK FULL;
       POUR refuses and adds no fry; BACK still walks to NAME. */
    setup_cancel(&S);
    tank_init(&S, 20261219u);
    while (S.n_fish < POP_CAP) if (tank_add_fish(&S, 0, 1) < 0) break;
    S.sd_unlocks |= SD_ITEM_LAB;
    S.sd_balance = 5000;
    progression_newborn_done(&S);
    S.clock = 100.0;
    ui_state_bind(&S);
    ui_port_remote_reset();
    CHECK(ui_state_dispatch(&S, "setup begin lab", resp, sizeof resp, &page, &err) == UI_OK, "lab opens (full)");
    CHECK(progression_lab_why(&S) == LAB_FULL, "full tank reads LAB_FULL");
    setup_lab_goto(&S, SETUP_PG_LAB_TUBE);
    int n2 = S.n_fish;
    pt_world_to_panel(PAGE_X + SETUP_LAB_BTN_X + SETUP_LAB_BTN_W / 2, PAGE_Y + SETUP_LAB_BTN_Y + SETUP_BTN_H / 2, &px, &py);
    S.clock += 1.0;
    CHECK(finger_tap(&S, px, py, resp, sizeof resp, &page, &err) == UI_OK, "tap on POUR accepted (full)");
    CHECK(setup_active() && setup_is_lab(), "FULL keeps the lab up");
    CHECK(S.n_fish == n2, "FULL adds no fry");
    pt_world_to_panel(PAGE_X + LAB_L + SETUP_LAB_BACK_W / 2, PAGE_Y + SETUP_LAB_BACK_Y + SETUP_BTN_H / 2, &px, &py);
    S.clock += 1.0;
    CHECK(finger_tap(&S, px, py, resp, sizeof resp, &page, &err) == UI_OK, "tap on BACK accepted (full)");
    CHECK(setup_active() && setup_is_lab() && setup_page() == SETUP_PG_LAB_NAME, "BACK still walks to NAME on FULL");
    setup_cancel(&S);
    return fails - start;
}

static int selftest_extra(void) {
    int start = fails;
    char resp[MAX_RESP], buf[MAX_RESP];
    int page, err; bool b = false;

    fresh_tank();

    /* --- valid sell: a third fish leaves and the wallet rises --- */
    while (T.n_fish < 3) { if (tank_add_fish(&T, 0, 1) < 0) break; }
    progression_newborn_done(&T);
    int s = T.n_fish - 1;
    CHECK(progression_fish_sellable(&T, s), "a third fish is sellable in this gate");
    if (progression_fish_sellable(&T, s)) {
        long before = T.sd_balance; int n0 = T.n_fish;
        char cmd[16]; snprintf(cmd, sizeof cmd, "sell %d", s);
        int rc = ui_state_dispatch(&T, cmd, resp, sizeof resp, &page, &err);
        CHECK(rc == UI_OK && page == UI_PAGE_CARD, "valid sell accepted");
        CHECK(T.n_fish == n0 - 1, "sell removed the fish");
        CHECK(T.sd_balance > before, "sell paid the wallet");
    }

    /* --- feed / clean accepted on the tank page --- */
    int rc = ui_state_dispatch(&T, "feed", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK && page == UI_PAGE_TANK, "feed accepted");
    rc = ui_state_dispatch(&T, "clean", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK && page == UI_PAGE_TANK, "clean accepted");

    /* --- non-autofeed setting keys round-trip through the snapshot --- */
    rc = ui_state_dispatch(&T, "set orient lock", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "set orient lock accepted");
    ui_state_json(buf, sizeof buf, UI_PAGE_SETTINGS);
    CHECK(j_bool(buf, "orient_lock", &b) && b, "orient lock reads back true");
    rc = ui_state_dispatch(&T, "set orient unlock", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "set orient unlock accepted");
    ui_state_json(buf, sizeof buf, UI_PAGE_SETTINGS);
    CHECK(j_bool(buf, "orient_lock", &b) && !b, "orient unlock reads back false");

    rc = ui_state_dispatch(&T, "set trickle off", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "set trickle off accepted");
    ui_state_json(buf, sizeof buf, UI_PAGE_SETTINGS);
    CHECK(j_bool(buf, "trickle_off", &b) && b, "trickle off reads back true");
    rc = ui_state_dispatch(&T, "set trickle on", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "set trickle on accepted");
    ui_state_json(buf, sizeof buf, UI_PAGE_SETTINGS);
    CHECK(j_bool(buf, "trickle_off", &b) && !b, "trickle on reads back false");

    rc = ui_state_dispatch(&T, "set auto off", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "set auto off accepted");
    ui_state_json(buf, sizeof buf, UI_PAGE_SETTINGS);
    CHECK(j_bool(buf, "light_auto", &b) && !b, "auto off reads back false");
    rc = ui_state_dispatch(&T, "set auto on", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "set auto on accepted");
    ui_state_json(buf, sizeof buf, UI_PAGE_SETTINGS);
    CHECK(j_bool(buf, "light_auto", &b) && b, "auto on reads back true");

    rc = ui_state_dispatch(&T, "set light off", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "set light off accepted");
    ui_state_json(buf, sizeof buf, UI_PAGE_SETTINGS);
    CHECK(j_bool(buf, "light_on", &b) && !b, "light off reads back false");
    rc = ui_state_dispatch(&T, "set light on", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "set light on accepted");
    ui_state_json(buf, sizeof buf, UI_PAGE_SETTINGS);
    CHECK(j_bool(buf, "light_on", &b) && b, "light on reads back true");

    /* --- setup happy path: begin -> next -> name -> next --- */
    rc = ui_state_dispatch(&T, "setup begin", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "setup begin accepted");
    bool named = false;
    for (int k = 0; k < 12; k++) {
        int pg = setup_page();
        if (pg == SETUP_PG_NAME_A || pg == SETUP_PG_NAME_B) { named = true; break; }
        rc = ui_state_dispatch(&T, "setup next", resp, sizeof resp, &page, &err);
        CHECK(rc == UI_OK, "setup next advances");
    }
    CHECK(named, "setup reached a name page");
    rc = ui_state_dispatch(&T, "setup name BUB", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "setup name typed on the name page");
    rc = ui_state_dispatch(&T, "setup next", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK, "setup next after name");
    setup_cancel(&T);

    /* --- card with the slot omitted defaults to slot 0 --- */
    rc = ui_state_dispatch(&T, "card", resp, sizeof resp, &page, &err);
    CHECK(rc == UI_OK && page == UI_PAGE_CARD, "card omitted slot accepted");
    CHECK(j_bool(resp, "valid", &b) && b, "card omitted slot shows fish 0");

    /* --- overflow: a snapshot that does not fit says `big`, no clipped body --- */
    char tiny[24];
    int big_rc = ui_state_json_slot(tiny, sizeof tiny, UI_PAGE_SHOP, 0);
    CHECK(big_rc == UI_ERR_BIG, "over-cap snapshot rejected as big");
    CHECK(tiny[0] != '{', "big reply carries no partial JSON body");
    CHECK(!strcmp(ui_err_token(UI_ERR_BIG), "big"), "err token: big");

    /* every OK snapshot on the full cap is a closed JSON object */
    char full[MAX_RESP];
    CHECK(ui_state_json(full, sizeof full, UI_PAGE_SHOP) == UI_OK && looks_json(full),
          "shop on full cap is a closed object");
    return fails - start;
}

/* THE SETUP VIEW'S SLOT IN `ui setup` (2026-12-20): the snapshot appends the cursor's slot, 0 while no
   page is up; a rename page with the pick on slot 2 reports 2. The door flow keeps that slot when the
   App rebuilds the page from the view. */
static int selftest_setup_slot(void) {
    int start = fails;
    static tank_t S;
    char buf[MAX_RESP];
    long slot;

    tank_init(&S, 20261220u);
    while (S.n_fish < 2) if (tank_add_fish(&S, 0, 1) < 0) break;
    S.clock = 100.0;
    ui_state_bind(&S);
    ui_port_remote_reset();
    setup_cancel(&S);

    /* inactive: no page up -> slot 0 */
    CHECK(ui_state_json(buf, sizeof buf, UI_PAGE_SETUP) == UI_OK, "setup json ok");
    CHECK(j_int(buf, "slot", &slot) && slot == 0, "setup: inactive reports slot 0");

    /* rename page with the pick on slot 2 -> slot 2 */
    setup_begin_rename(&S, 1);
    setup_activate(&S, SETUP_HIT_SLOT0 + 2);
    CHECK(setup_active() && setup_slot() == 2, "rename opens with the pick on slot 2");
    CHECK(ui_state_json(buf, sizeof buf, UI_PAGE_SETUP) == UI_OK, "setup json ok (rename up)");
    CHECK(j_int(buf, "slot", &slot) && slot == 2, "setup: rename up reports slot 2");
    setup_cancel(&S);
    return fails - start;
}

/* THE OCTOPUS MIRROR (2026-12-20, Task 2): the App mirrors the board's octopus
   visible state over `evt ui`'s appended `octo` array. The mirror get/put must
   round-trip the on/off body, pose, expression, dig/hide/den/lane/camo/raise
   states; put(NULL) clears the board body, an on mirror paints its picture. */
/* Bug 4 round 2 (2026-12-20): the breeding tool's glass state lives in a
 * render.c file static (g_bp). The App's native renderer draws from a tank_t
 * copy, so its g_bp is always zero: fish cannot be picked, the tool cannot be
 * exited. render_breed_mirror_get/put carry the six display fields
 * [on, set, a, pa, pb, say] across processes; a nil/short put clears to the
 * plain-tool state. */
static int selftest_breed_mirror(void) {
    int start = fails;
    int m[BREED_MIRROR_N], m2[BREED_MIRROR_N];

    fresh_tank();
    T.n_fish = 2;
    T.fish[0].x = 120.0f; T.fish[0].y = 150.0f; T.fish[0].away = false; T.fish[0].born_away = false;
    T.fish[0].uid = 101; T.fish[0].stage = STAGE_ADULT;
    T.fish[1].x = 280.0f; T.fish[1].y = 160.0f; T.fish[1].away = false; T.fish[1].born_away = false;
    T.fish[1].uid = 202; T.fish[1].stage = STAGE_ADULT;
    T.sd_balance = 100;
    tank_set_tool(&T, TOOL_BREED);
    render_breed_tool_up(&T);

    /* 1. tool just picked up: the mirror is all zero */
    render_breed_mirror_get(&T, m, BREED_MIRROR_N);
    CHECK(m[0] == 0 && m[1] == 0 && m[2] == 0 && m[3] == 0 && m[4] == 0 && m[5] == 0,
          "breed mirror: tool_up reads all zero");

    /* 2. pick the first fish: marked only (on=0, set=0, a=101) */
    render_breed_pick(&T, 0);
    render_breed_mirror_get(&T, m, BREED_MIRROR_N);
    CHECK(m[0] == 0 && m[1] == 0 && m[2] == 101 && m[3] == 0 && m[4] == 0 && m[5] == 0,
          "breed mirror: first pick marks fish 101");

    /* 3. board frame vs no-mirror frame: the bug itself. The board kept the
       marked ring; the App's g_bp is zero, so it draws the plain tool state. */
    memset(fba, 0, sizeof fba);
    render_tool_chip(&T, -1, fba, TANK_W);
    render_breed_card(&T, fba, TANK_W);
    render_breed_mirror_put(&T, NULL, 0);
    render_breed_mirror_get(&T, m2, BREED_MIRROR_N);
    CHECK(m2[0] == 0 && m2[1] == 0 && m2[2] == 0 && m2[3] == 0 && m2[4] == 0 && m2[5] == 0,
          "breed mirror: put(NULL,0) clears every field");
    memset(fbb, 0, sizeof fbb);
    render_tool_chip(&T, -1, fbb, TANK_W);
    render_breed_card(&T, fbb, TANK_W);
    CHECK(memcmp(fba, fbb, sizeof fba) != 0,
          "breed mirror: the no-mirror frame misses the marked ring (Bug 4)");

    /* the no-mirror frame is the fresh tool_up frame: without the mirror the
       App always draws the FIRST-FISH hint, never the marked state. */
    memset(fbc, 0, sizeof fbc);
    tank_set_tool(&T, TOOL_BREED);
    render_breed_tool_up(&T);
    render_tool_chip(&T, -1, fbc, TANK_W);
    render_breed_card(&T, fbc, TANK_W);
    CHECK(memcmp(fbb, fbc, sizeof fbb) == 0,
          "breed mirror: no mirror = the fresh tool_up frame");

    /* 4. mirror restored: read-back equals the wire array, frame equals board */
    render_breed_mirror_put(&T, m, BREED_MIRROR_N);
    render_breed_mirror_get(&T, m2, BREED_MIRROR_N);
    for (int i = 0; i < BREED_MIRROR_N; i++) CHECK(m2[i] == m[i], "breed mirror: put(m) reads back m");
    memset(fbb, 0, sizeof fbb);
    render_tool_chip(&T, -1, fbb, TANK_W);
    render_breed_card(&T, fbb, TANK_W);
    CHECK(memcmp(fbb, fba, sizeof fbb) == 0,
          "breed mirror: the mirrored frame matches the board frame byte-for-byte");

    /* 5. second fish: the PAIR card opens (on=1, set=0, a=101, pa=101, pb=202) */
    render_breed_pick(&T, 1);
    render_breed_mirror_get(&T, m2, BREED_MIRROR_N);
    CHECK(m2[0] == 1 && m2[1] == 0 && m2[2] == 101 && m2[3] == 101 && m2[4] == 202 && m2[5] == 0,
          "breed mirror: second pick opens the PAIR card");
    memset(fba, 0, sizeof fba);
    render_tool_chip(&T, -1, fba, TANK_W);
    render_breed_card(&T, fba, TANK_W);
    render_breed_mirror_put(&T, NULL, 0);
    memset(fbb, 0, sizeof fbb);
    render_tool_chip(&T, -1, fbb, TANK_W);
    render_breed_card(&T, fbb, TANK_W);
    CHECK(memcmp(fba, fbb, sizeof fba) != 0, "breed mirror: no-mirror frame misses the PAIR card");
    render_breed_mirror_put(&T, m2, BREED_MIRROR_N);
    memset(fbb, 0, sizeof fbb);
    render_tool_chip(&T, -1, fbb, TANK_W);
    render_breed_card(&T, fbb, TANK_W);
    CHECK(memcmp(fbb, fba, sizeof fbb) == 0,
          "breed mirror: mirrored PAIR-card frame matches the board frame");

    /* 6. say lapses: say_until = clock + 2.0; past that the hint falls back */
    int say[BREED_MIRROR_N] = {0, 0, 0, 0, 0, 1};
    render_breed_mirror_put(&T, say, BREED_MIRROR_N);
    render_breed_mirror_get(&T, m, BREED_MIRROR_N);
    CHECK(m[5] == 1, "breed mirror: say=1 reads back while fresh");
    T.clock += 1.0;
    render_breed_mirror_get(&T, m, BREED_MIRROR_N);
    CHECK(m[5] == 1, "breed mirror: say still on after 1.0 s");
    T.clock += 1.5;
    render_breed_mirror_get(&T, m, BREED_MIRROR_N);
    CHECK(m[5] == 0, "breed mirror: say lapses after 2.5 s");
    int nosay[BREED_MIRROR_N] = {0};
    render_breed_mirror_put(&T, nosay, BREED_MIRROR_N);
    render_breed_mirror_get(&T, m, BREED_MIRROR_N);
    CHECK(m[5] == 0, "breed mirror: say=0 clears say_until");

    /* 7. high uid round-trips: the wire keeps the bit pattern through (int) */
    T.fish[0].uid = 0x80000001u;
    T.fish[1].uid = 0xFFFFFFF0u;
    tank_set_tool(&T, TOOL_BREED);
    render_breed_tool_up(&T);
    render_breed_pick(&T, 0);
    render_breed_pick(&T, 1);
    render_breed_mirror_get(&T, m, BREED_MIRROR_N);
    CHECK(m[2] == (int)0x80000001u && m[3] == (int)0x80000001u && m[4] == (int)0xFFFFFFF0u,
          "breed mirror: high uid round-trips signed");
    render_breed_mirror_put(&T, NULL, 0);
    render_breed_mirror_put(&T, m, BREED_MIRROR_N);
    render_breed_mirror_get(&T, m2, BREED_MIRROR_N);
    for (int i = 0; i < BREED_MIRROR_N; i++) CHECK(m2[i] == m[i], "breed mirror: high uid put/get round-trips");
    memset(fba, 0, sizeof fba);
    render_tool_chip(&T, -1, fba, TANK_W);
    render_breed_card(&T, fba, TANK_W);
    render_breed_mirror_put(&T, NULL, 0);
    memset(fbb, 0, sizeof fbb);
    render_tool_chip(&T, -1, fbb, TANK_W);
    render_breed_card(&T, fbb, TANK_W);
    CHECK(memcmp(fba, fbb, sizeof fba) != 0, "breed mirror: high uid board frame misses the mirror");
    render_breed_mirror_put(&T, m, BREED_MIRROR_N);
    memset(fbb, 0, sizeof fbb);
    render_tool_chip(&T, -1, fbb, TANK_W);
    render_breed_card(&T, fbb, TANK_W);
    CHECK(memcmp(fbb, fba, sizeof fbb) == 0,
          "breed mirror: high uid mirrored frame matches the board frame");

    /* 8. clear: nil put and a short (n < 6) put both clear to zero */
    render_breed_mirror_put(&T, m, BREED_MIRROR_N);
    render_breed_mirror_put(&T, NULL, 0);
    render_breed_mirror_get(&T, m, BREED_MIRROR_N);
    CHECK(m[0] == 0 && m[1] == 0 && m[2] == 0 && m[3] == 0 && m[4] == 0 && m[5] == 0,
          "breed mirror: put(NULL,0) leaves all zero");
    render_breed_mirror_put(&T, m, 5);
    render_breed_mirror_get(&T, m, BREED_MIRROR_N);
    CHECK(m[0] == 0 && m[1] == 0 && m[2] == 0 && m[3] == 0 && m[4] == 0 && m[5] == 0,
          "breed mirror: put(m,5) leaves all zero");

    return fails - start;
}

static int selftest_octo_mirror(void) {
    int start = fails;
    octo_mirror_t m, m2;
    int v[OCTO_MIRROR_N], v2[OCTO_MIRROR_N];

    /* fresh board: off, the neutral defaults */
    octopus_mirror_get(&m);
    CHECK(m.on == 0, "octo mirror: off board reports on=0");
    CHECK(m.dir == 1, "octo mirror: default dir=1");
    CHECK(m.den_item == -1, "octo mirror: default den_item=-1");
    CHECK(m.droop == 100, "octo mirror: default droop=1 (x100)");

    /* place a grown octopus through the engine; the mirror reads it back */
    octopus_proto_set(1, 120, 150.0f, 300.0f, 60.0f, 340.0f);
    octopus_mirror_get(&m);
    CHECK(m.on == 1, "octo mirror: placed octopus reports on=1");
    CHECK(m.growth == 120, "octo mirror: growth reads back");
    CHECK(m.mode == 0, "octo mirror: at rest mode=0");
    CHECK(abs(m.x - 1500) <= 1, "octo mirror: x reads back within 0.1 px");
    CHECK(abs(m.floor - 3000) <= 1, "octo mirror: floor reads back within 0.1 px");

    /* to_ints / from_ints round trip: the 25 wire ints are preserved */
    octopus_mirror_to_ints(&m, v);
    octopus_mirror_from_ints(v, &m2);
    octopus_mirror_to_ints(&m2, v2);
    for (int i = 0; i < OCTO_MIRROR_N; i++) CHECK(v[i] == v2[i], "octo mirror: ints round trip");

    /* put(NULL) clears the body: proto off, no picture */
    octopus_mirror_put(NULL);
    CHECK(octopus_proto_on() == 0, "octo mirror: put(NULL) turns the body off");
    CHECK(octopus_grid() == NULL, "octo mirror: off body paints no picture");

    /* put an on mirror back: the picture is drawn and has body pixels */
    octopus_mirror_put(&m);
    CHECK(octopus_proto_on() == 1, "octo mirror: put(on) restores the body");
    const octo_grid_t *g = octopus_grid();
    CHECK(g != NULL, "octo mirror: on body paints a picture");
    int body_px = 0;
    if (g) {
        for (int gy = 0; gy < g->h; gy++)
            for (int gx = 0; gx < g->w; gx++)
                body_px += g->part[gy * OCTO_GW + gx] != 0;
    }
    CHECK(body_px > 0, "octo mirror: on body has octopus pixels");

    /* hidden / inside-den state from the wire: hide keeps the body alive but
       unpainted; den_item / inn / den_d restore. */
    int hid[OCTO_MIRROR_N] = {0};
    hid[0] = 1; hid[1] = 120; hid[11] = 80; hid[12] = 70; hid[13] = 2; hid[16] = 1;
    octopus_mirror_from_ints(hid, &m2);
    octopus_mirror_put(&m2);
    CHECK(octopus_proto_on() == 1, "octo mirror: hidden body stays on");
    CHECK(octopus_grid() == NULL, "octo mirror: hidden body paints no picture");
    CHECK(octopus_den_item() == 2, "octo mirror: den_item restores");

    /* a JET pose restores its mode */
    int jet[OCTO_MIRROR_N] = {0};
    jet[0] = 1; jet[1] = 120; jet[9] = 3;
    octopus_mirror_from_ints(jet, &m2);
    octopus_mirror_put(&m2);
    CHECK(octopus_mode() == 3, "octo mirror: jet mode restores");

    /* Same growth, changed pose/position: the body must be laid out fresh, no
       arm tips / joints / pose seed from the previous mirror survive. After a
       same-growth re-put the arm span must match a freshly proto_set reference;
       stale tips would drag the span back toward the old body position. */
    int sm[OCTO_MIRROR_N] = {0};
    sm[0] = 1; sm[1] = 120;
    sm[2] = 2100; sm[3] = 0; sm[4] = 3000; sm[5] = 600; sm[6] = 3400;
    sm[9] = 0; sm[10] = 1;
    octopus_mirror_from_ints(sm, &m2);

    /* reference: fresh proto_set at the mirror's position, then the same fields */
    octopus_proto_set(1, 120, 210.0f, 300.0f, 60.0f, 340.0f);
    octopus_mirror_put(&m2);
    const float span_ref = octopus_span();

    /* stale path: body on at the SAME growth but another position; the second
       mirror must reset the arm layout instead of keeping the old tips. */
    octopus_proto_set(1, 120, 90.0f, 300.0f, 60.0f, 340.0f);
    octopus_mirror_put(&m2);
    const float span_stale = octopus_span();
    CHECK(span_stale - span_ref <= 1.0f && span_ref - span_stale <= 1.0f,
          "octo mirror: same-growth re-put lays arms out fresh (no stale tips)");

    return fails - start;
}

/* Task 3 (Bug 3): a bought critter can be shelved; the appended `ui shop
 * unshelve <id>` PUT BACK brings a shelved critter home; a water at the critter
 * cap refuses with `full` and leaves the critter on the shelf. */
static int selftest_critter_shelve(void) {
    int start = fails;
    static tank_t S;
    char resp[MAX_RESP];

    tank_init(&S, 20261220u);
    S.sd_balance = 500;
    S.sd_unlocks = SD_ITEM_SNAIL | SD_ITEM_SHRIMP;
    ui_state_bind(&S);
    ui_port_remote_reset();
    setup_cancel(&S);

    /* (1) shelve the snail: OK, it leaves the water, the shop row still reads
     * owned (a shelved critter keeps its unlock). */
    CHECK(ds(&S, "shop shelve 1") == UI_OK, "shelve snail ok");
    CHECK(g_page == UI_PAGE_SHOP, "shelve refreshes the shop page");
    CHECK(S.sd_shelved & SD_ITEM_SNAIL, "snail is on the shelf");
    CHECK(!tank_crit_in(&S, SD_ITEM_SNAIL), "snail is out of the water");
    ui_state_json(resp, sizeof resp, UI_PAGE_SHOP);
    const char *snail = j_arr_obj(resp, "items", 1);
    bool owned = false;
    CHECK(snail && j_bool(snail, "owned", &owned) && owned, "snail row still owned");

    /* (2) shelving twice: already on the shelf -> not_owned. */
    CHECK(ds(&S, "shop shelve 1") == UI_ERR_NOT_OWNED, "shelve snail twice: not_owned");

    /* (3) the shrimp shelves; a decor shelves (no regression); an unowned
     * critter refuses; a critter can never be sold back. */
    CHECK(ds(&S, "shop shelve 5") == UI_OK, "shelve shrimp ok");
    S.sd_unlocks |= SD_ITEM_PLANT;
    CHECK(ds(&S, "shop shelve 0") == UI_OK, "shelve plant ok (decor no regression)");
    CHECK(ds(&S, "shop shelve 10") == UI_ERR_NOT_OWNED, "shelve unowned crab: not_owned");
    long bal_before = S.sd_balance;
    CHECK(ds(&S, "shop sell 1") == UI_ERR_NOT_OWNED, "sell snail: not_owned");
    CHECK(S.sd_balance == bal_before, "critter sell left the wallet whole");

    /* (4) PUT BACK the snail: OK, it returns to the water; a second PUT BACK
     * refuses; a critter still has no placement page; non-critter unshelve
     * refuses; an unowned critter refuses. */
    CHECK(ds(&S, "shop unshelve 1") == UI_OK, "unshelve snail ok");
    CHECK(!(S.sd_shelved & SD_ITEM_SNAIL), "snail left the shelf");
    CHECK(tank_crit_in(&S, SD_ITEM_SNAIL), "snail is back in the water");
    CHECK(ds(&S, "shop unshelve 1") == UI_ERR_NOT_OWNED, "unshelve snail twice: not_owned");
    CHECK(ds(&S, "setup begin place 1") == UI_ERR_BAD_ARG, "critter still has no placement page");
    CHECK(ds(&S, "shop unshelve 0") == UI_ERR_BAD_ARG, "unshelve a decor: bad_arg");
    CHECK(ds(&S, "shop unshelve 7") == UI_ERR_NOT_OWNED, "unshelve unowned seahorse: not_owned");

    /* (5) full water: shrimp back in; the other four critters unlocked; the
     * snail shelved fills the tank; PUT BACK refuses FULL, the snail stays on
     * the shelf, the error token is `full`. */
    CHECK(ds(&S, "shop unshelve 5") == UI_OK, "unshelve shrimp ok");
    S.sd_unlocks |= SD_ITEM_URCHIN | SD_ITEM_SEAHORSE | SD_ITEM_CRAB | SD_ITEM_OCTOPUS;
    CHECK(ds(&S, "shop shelve 1") == UI_OK, "shelve snail ok (full tank)");
    CHECK(!tank_crit_room(&S), "the water is at the critter cap");
    int rc = ds(&S, "shop unshelve 1");
    CHECK(rc == UI_ERR_FULL, "unshelve at the cap: full");
    CHECK(!strcmp(ui_err_token(UI_ERR_FULL), "full"), "err token: full");
    CHECK(S.sd_shelved & SD_ITEM_SNAIL, "snail stays shelved on full");
    CHECK(!tank_crit_in(&S, SD_ITEM_SNAIL), "snail stays out of the water on full");
    return fails - start;
}

int selftest_ui_state(void) {
    fresh_tank();
    fails = 0;
    fails += selftest_pages();
    fails += selftest_actions();
    fails += selftest_gap_verbs();
    fails += selftest_extra();
    fails += selftest_name_utf8();
    fails += selftest_touch();
    fails += selftest_companion_gestures();
    fails += selftest_touch_verbs();
    fails += selftest_card_blank_tap();
    fails += selftest_light_startle();
    fails += selftest_setup_remote_finger();
    fails += selftest_lab_tube_finger();
    fails += selftest_setup_slot();
    fails += selftest_breed_mirror();
    fails += selftest_octo_mirror();
    fails += selftest_critter_shelve();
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
