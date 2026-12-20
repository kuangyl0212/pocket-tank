/* ui_state.c -- Task 6: the board's half of the companion App pages.
 *
 * Platform-agnostic. Reads the running tank's existing state machines and
 * writes compact JSON for the App to render; applies actions back through the
 * existing wallet / setup / progression / settings APIs. No pixels, no new
 * economy rules, no serializer library: a handful of append calls over a
 * fixed buffer. See docs/ui-protocol.md for the pinned contract.
 */
#include "ui_state.h"
#include "touch_ui.h"

#include "progression.h"
#include "setup.h"
#include "backgrounds.h"
#include "render.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>

static tank_t *s_t;   /* the bound running tank; NULL = no tank bound yet */

void ui_state_bind(tank_t *t) { s_t = t; }

/* ---- tiny JSON append builder ---- */

typedef struct {
    char   *s;
    size_t  cap, len;
    bool    overflow;   /* a snapshot would not fit: no partial body is emitted */
} jb_t;

static void jb_init(jb_t *b, char *out, size_t cap) {
    b->s = out; b->cap = cap; b->len = 0; b->overflow = false;
    if (cap) out[0] = '\0';
}

static void jb_put(jb_t *b, const char *fmt, ...) {
    if (b->overflow || !b->cap) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);   /* required length first */
    va_end(ap);
    if (n < 0) return;
    const size_t need = (size_t)n;
    if (b->len + need > b->cap - 1) { b->overflow = true; return; }
    va_start(ap, fmt);
    vsnprintf(b->s + b->len, b->cap - b->len, fmt, ap);
    va_end(ap);
    b->len += need;
}

/* write a JSON string: escape `"`, `\`, newline/return/tab and control chars;
 * every other byte (including UTF-8 multibyte sequences) passes through whole. */
static void jb_str(jb_t *b, const char *v) {
    jb_put(b, "\"");
    if (v) {
        for (const unsigned char *p = (const unsigned char *)v; *p; p++) {
            switch (*p) {
                case '"':  jb_put(b, "\\\""); break;
                case '\\': jb_put(b, "\\\\"); break;
                case '\n': jb_put(b, "\\n");  break;
                case '\r': jb_put(b, "\\r");  break;
                case '\t': jb_put(b, "\\t");  break;
                default:
                    if (*p < 0x20) jb_put(b, "\\u%04x", *p);
                    else { char c = (char)*p; jb_put(b, "%c", c); }
            }
        }
    }
    jb_put(b, "\"");
}

/* 0..10 drive -> rounded int (drives are floats in the reflex layer) */
static int r9(float v) { if (v < 0) v = 0; if (v > 10) v = 10; return (int)(v + 0.5f); }

/* stable button symbol for a TOUCH_UI_* action code; "" when the action carries
 * no button identity. The App matches on this rather than the numeric code. */
static const char *btn_name(int act) {
    switch (act) {
    case TOUCH_UI_GIVE_MODAL: return "give";
    case TOUCH_UI_TOOL:       return "tool";
    case TOUCH_UI_NEXT:       return "next";
    case TOUCH_UI_NAV:        return "nav";
    case TOUCH_UI_SHELVE:     return "shelve";
    case TOUCH_UI_NAME:       return "name";
    case TOUCH_UI_COLLECT:    return "collect";
    case TOUCH_UI_CARD_OPEN:  return "card";
    case TOUCH_UI_COIN:       return "coin";
    case TOUCH_UI_BREED:      return "breed";
    default:                  return "";
    }
}
/* 0..1 personality -> rounded 0..10 */
static int r10(float v) { if (v < 0) v = 0; if (v > 1) v = 1; return (int)(v * 10.0f + 0.5f); }

/* strict integer parse: the whole argument must be one non-negative decimal
 * number, no garbage prefix/suffix, no overflow. `atoi` collapses `xyz` to 0,
 * which the API must not do. Callers bound the range. */
static bool strict_int(const char *s, long *out) {
    if (!s || !*s) return false;
    errno = 0;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (errno == ERANGE || end == s || *end != '\0') return false;
    *out = v;
    return true;
}

/* parse two panel integers 0..239: strict, no trailing garbage (the same gate
 * the legacy `touch` verb applies). */
static bool parse_panel_xy(const char *arg, long *x, long *y) {
    const char *p = arg;
    while (*p == ' ') p++;
    const char *qx = p;
    while (*p && *p != ' ') p++;
    char xtok[16];
    size_t nx = (size_t)(p - qx);
    if (nx >= sizeof xtok) return false;
    memcpy(xtok, qx, nx); xtok[nx] = '\0';
    while (*p == ' ') p++;
    const char *qy = p;
    while (*p && *p != ' ') p++;
    char ytok[16];
    size_t ny = (size_t)(p - qy);
    if (ny >= sizeof ytok) return false;
    memcpy(ytok, qy, ny); ytok[ny] = '\0';
    if (*p) return false;
    long a, b;
    if (!strict_int(xtok, &a) || !strict_int(ytok, &b) ||
        a < 0 || a > 239 || b < 0 || b > 239) return false;
    *x = a; *y = b;
    return true;
}

/* parse two fish slots 0..n_fish-1: strict integers, no trailing garbage. */
static bool parse_pair_slots(tank_t *t, const char *arg, long *a, long *b) {
    const char *p = arg;
    while (*p == ' ') p++;
    const char *qa = p;
    while (*p && *p != ' ') p++;
    char atok[16];
    size_t na = (size_t)(p - qa);
    if (na >= sizeof atok) return false;
    memcpy(atok, qa, na); atok[na] = '\0';
    while (*p == ' ') p++;
    const char *qb = p;
    while (*p && *p != ' ') p++;
    char btok[16];
    size_t nb = (size_t)(p - qb);
    if (nb >= sizeof btok) return false;
    memcpy(btok, qb, nb); btok[nb] = '\0';
    if (*p) return false;
    long x, y;
    if (!strict_int(atok, &x) || !strict_int(btok, &y) ||
        x < 0 || x >= t->n_fish || y < 0 || y >= t->n_fish) return false;
    *a = x; *b = y;
    return true;
}

/* ---- page snapshots ---- */

static const char *setup_flow_token(void) {
    if (setup_is_evolve()) return "evolve";
    if (setup_is_lab())    return "lab";
    if (setup_is_about()) return "about";
    if (setup_is_rename()) return "rename";
    if (setup_is_place())  return "place";
    if (setup_is_birth()) {
        int pg = setup_page();
        if (pg == SETUP_PG_BORN)      return "born";
        if (pg == SETUP_PG_NAME_NEW)  return "name";
        return "family";
    }
    switch (setup_page()) {
        case SETUP_PG_WELCOME:   return "welcome";
        case SETUP_PG_BODY_A:
        case SETUP_PG_BODY_B:    return "body";
        case SETUP_PG_FINS_A:
        case SETUP_PG_FINS_B:    return "fins";
        case SETUP_PG_COLORS_A:
        case SETUP_PG_COLORS_B:  return "color";
        case SETUP_PG_NAME_A:
        case SETUP_PG_NAME_B:    return "name";
        case SETUP_PG_BUBBLES:   return "bubbles";
        case SETUP_PG_CARE:      return "care";
        default:                 return "";
    }
}

/* THE LAB'S FRY (Task B, 2026-12-19): the lab's pages are about a fish that is
 * not in the tank, so `setup_view_t`'s 8 integers cannot carry it and the phone
 * cannot draw those pages from `page` alone. Appended as its own object - the
 * keys above it keep their places - and null whenever the lab is shut, so an
 * older phone reads the reply it always did. */
static void json_lab(jb_t *b) {
    const fish_t *f = setup_lab_fish();
    if (!f) { jb_put(b, "null"); return; }
    jb_put(b, "{\"shape\":%u,\"fins\":%u,\"pattern\":%u,", (unsigned)f->shape, (unsigned)f->fins, (unsigned)f->pattern);
    jb_put(b, "\"body\":[%u,%u],", (unsigned)f->body[0], (unsigned)f->body[1]);
    jb_put(b, "\"finl\":[%u,%u,%u],", (unsigned)f->finl[0], (unsigned)f->finl[1], (unsigned)f->finl[2]);
    jb_put(b, "\"color\":%lu,\"fin\":%lu,\"accent\":%lu,",
           (unsigned long)f->color, (unsigned long)f->fin, (unsigned long)f->accent);
    jb_put(b, "\"preset\":%d,\"name\":", f->preset);
    jb_str(b, f->name);
    jb_put(b, "}");
}

static void json_setup(jb_t *b) {
    const char *nm = "";
    int f = setup_fish();
    if (s_t && f >= 0 && f < s_t->n_fish) nm = s_t->fish[f].name;

    jb_put(b, "{\"pending\":%s,", progression_setup_pending() ? "true" : "false");
    jb_put(b, "\"active\":%s,", setup_active() ? "true" : "false");
    jb_put(b, "\"page\":%d,", setup_page());
    jb_put(b, "\"flow\":\"%s\",", setup_flow_token());
    jb_put(b, "\"fish\":%d,", f);
    jb_put(b, "\"newborn\":%d,", progression_newborn());
    jb_put(b, "\"name\":");
    jb_str(b, nm);
    jb_put(b, ",\"lab\":");
    json_lab(b);
    /* (2026-12-20, appended after `lab`: the cursor's slot, so the App mirror of a name page lights the
       slot the board is on even before the next `evt ui` heartbeat; an older phone reading only the
       keys before it is unaffected. 0 while no page is up.) */
    jb_put(b, ",\"slot\":%d", setup_active() ? setup_slot() : 0);
    jb_put(b, "}");
}

static void json_shop(jb_t *b) {
    const tank_t *t = s_t;
    jb_put(b, "{\"balance\":%d,\"earned\":%d,", t ? t->sd_balance : 0, t ? t->sd_earned : 0);

    jb_put(b, "\"items\":[");
    for (int i = 0; i < SD_ITEM_COUNT; i++) {
        const sd_item_t *it = &SD_ITEMS[i];
        bool owned = t && (t->sd_unlocks & it->bit) != 0;
        int stage = t ? progression_stage(t, i) : 0;
        int next  = t ? progression_next_price(t, i) : it->price;
        jb_put(b, "%s{", i ? "," : "");
        jb_put(b, "\"id\":%d,", i);
        jb_put(b, "\"name\":");  jb_str(b, it->name);
        jb_put(b, ",\"words\":"); jb_str(b, it->words);
        jb_put(b, ",\"price\":%d,", it->price);
        jb_put(b, "\"owned\":%s,", owned ? "true" : "false");
        jb_put(b, "\"stage\":%d,", stage);
        jb_put(b, "\"stages\":%d,", progression_stages(i));
        jb_put(b, "\"next_price\":%d", next);
        jb_put(b, "}");
    }
    jb_put(b, "],");

    jb_put(b, "\"breed\":{\"owned\":%s,\"price\":%d},",
           (t && progression_breed_owned(t)) ? "true" : "false", SD_PRICE_BREED);
    jb_put(b, "\"lab\":{\"owned\":%s,\"price\":%d},",
           (t && progression_lab_owned(t)) ? "true" : "false", SD_PRICE_LAB);

    jb_put(b, "\"fry\":{\"for_sale\":%s,\"left\":%d,\"price\":%d,\"offers\":[",
           (t && progression_fry_for_sale(t)) ? "true" : "false",
           progression_fry_left(), SD_PRICE_FRY);
    for (int k = 0; k < FRY_OFFER_N; k++) {
        fry_offer_t o;
        progression_fry_offer(k, &o);
        jb_put(b, "%s{", k ? "," : "");
        jb_put(b, "\"k\":%d,", k);
        jb_put(b, "\"sold\":%s,", o.sold ? "true" : "false");
        jb_put(b, "\"body\":%u,", o.body);
        jb_put(b, "\"accent\":%u", o.accent);
        jb_put(b, "}");
    }
    jb_put(b, "]}");
    jb_put(b, "}");
}

static void json_settings(jb_t *b) {
    const tank_t *t = s_t;
    jb_put(b, "{");
    jb_put(b, "\"light_on\":%s,",   t && t->light_on ? "true" : "false");
    jb_put(b, "\"light_auto\":%s,", t && t->light_auto ? "true" : "false");
    jb_put(b, "\"light_idle_s\":%d,", t ? t->light_idle_s : 0);
    jb_put(b, "\"idle\":%d,", t ? t->light_idle_s : 0);
    jb_put(b, "\"gfx\":%d,", ui_port_device_get("gfx"));
    jb_put(b, "\"vig\":%s,", ui_port_device_get("vigoff") == 0 ? "true" : "false");
    jb_put(b, "\"screen_turned\":%s,", t && tank_screen_turned(t) ? "true" : "false");
    jb_put(b, "\"orient_lock\":%s,", t && t->orient_lock ? "true" : "false");
    jb_put(b, "\"autofeed_off\":%s,", t && t->autofeed_off ? "true" : "false");
    jb_put(b, "\"trickle_off\":%s,", t && t->trickle_off ? "true" : "false");
    jb_put(b, "\"bg\":%d,", t ? t->bg_now : 0);
    jb_put(b, "\"version\":"); jb_str(b, version_port_string());
    const char *hw = board_port_hw();
    jb_put(b, ",\"board\":"); jb_str(b, hw ? hw : "");
    jb_put(b, "}");
}

static void json_card(jb_t *b, int slot) {
    const tank_t *t = s_t;
    bool valid = t && slot >= 0 && slot < t->n_fish;
    jb_put(b, "{\"valid\":%s,\"slot\":%d,", valid ? "true" : "false", slot);
    if (!valid) { jb_put(b, "}"); return; }

    const fish_t *f = &t->fish[slot];
    jb_put(b, "\"name\":"); jb_str(b, f->name);
    jb_put(b, ",\"stage\":"); jb_str(b, STAGE_NAMES[f->stage]);
    jb_put(b, ",\"stage_i\":%d,", f->stage);
    jb_put(b, "\"hunger\":%d,",     r9(f->hunger));
    jb_put(b, "\"energy\":%d,",     r9(f->energy));
    jb_put(b, "\"stress\":%d,",     r9(f->stress));
    jb_put(b, "\"curiosity\":%d,",   r9(f->curiosity));
    jb_put(b, "\"trust\":%d,",       r9(f->trust));
    jb_put(b, "\"bold\":%d,",       r10(f->bold));
    jb_put(b, "\"sociable\":%d,",   r10(f->sociable));
    jb_put(b, "\"age_s\":%d,",       (int)progression_age_s(t, slot));
    jb_put(b, "\"size\":%d,",       (int)(f->size * 100.0f + 0.5f));
    jb_put(b, "\"color\":%u,",       f->color);
    jb_put(b, "\"fin\":%u,",         f->fin);
    jb_put(b, "\"accent\":%u,",      f->accent);
    jb_put(b, "\"eaten\":%d,",       f->eaten);
    jb_put(b, "\"eaten_player\":%d,", f->eaten_player);
    jb_put(b, "\"evo\":%d,",         f->evo);
    jb_put(b, "\"evo_ready\":%s,",   tank_evo_ready(f) ? "true" : "false");
    jb_put(b, "\"sellable\":%s,",    progression_fish_sellable(t, slot) ? "true" : "false");
    jb_put(b, "\"value\":%d",        progression_fish_value(t, slot));
    jb_put(b, "}");
}

int ui_state_json_slot(char *out, size_t cap, int which, int slot) {
    jb_t b;
    jb_init(&b, out, cap);
    switch (which) {
        case UI_PAGE_SETUP:     json_setup(&b); break;
        case UI_PAGE_SHOP:      json_shop(&b);  break;
        case UI_PAGE_SETTINGS:  json_settings(&b); break;
        case UI_PAGE_CARD:      json_card(&b, slot); break;
        default:                jb_put(&b, "{}"); break;
    }
    if (b.overflow) {                          /* did not fit: no clipped body */
        if (cap) out[0] = '\0';
        return UI_ERR_BIG;
    }
    return UI_OK;
}

int ui_state_json(char *out, size_t cap, int which) {
    return ui_state_json_slot(out, cap, which, 0);
}

/* ---- actions ---- */

static int snap_page(char *out, size_t cap, int page) {
    return ui_state_json_slot(out, cap, page, 0);
}

static int act_setup(tank_t *t, const char *arg, char *out, size_t cap,
                     int *page, int *err) {
    char sub[16];
    size_t i = 0;
    while (*arg && *arg != ' ' && i < sizeof(sub) - 1) sub[i++] = *arg++;
    sub[i] = '\0';
    const char *val = arg;
    while (*val == ' ') val++;

    if (!strcmp(sub, "begin")) {
        const char *rest = val;
        while (*rest == ' ') rest++;
        if (*rest == '\0') {
            setup_begin(t);                                   /* bare begin: the first-run wizard, as today */
        } else {
            char sub2[16];
            size_t j = 0;
            while (*rest && *rest != ' ' && j < sizeof(sub2) - 1) sub2[j++] = *rest++;
            sub2[j] = '\0';
            const char *val2 = rest;
            while (*val2 == ' ') val2++;

            if (!strcmp(sub2, "place")) {
                long id;
                if (!strict_int(val2, &id) || id < 0 || id >= SD_ITEM_COUNT ||
                    !tank_decor_placeable((int)id)) {
                    *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG;
                }
                if (!tank_decor_in(t, (int)id)) progression_unshelve(t, (int)id);  /* idempotent: already in, no-op */
                setup_begin_place(t, (int)id);
            } else if (!strcmp(sub2, "rename")) {
                long slot;
                if (!strict_int(val2, &slot) || slot < 0 || slot >= t->n_fish) {
                    *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG;
                }
                setup_begin_rename(t, (int)slot);
            } else if (!strcmp(sub2, "critrename")) {
                long k;
                if (!strict_int(val2, &k) || k < 0 || k >= CRIT_NAME_N) {
                    *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG;
                }
                if (!(t->sd_unlocks & tank_crit_name_item((int)k))) {
                    *err = UI_ERR_NOT_OWNED; return UI_ERR_NOT_OWNED;
                }
                setup_begin_crit_rename(t, (int)k);
            } else if (!strcmp(sub2, "about")) {
                long slot;
                if (!strict_int(val2, &slot) || slot < 0 || slot >= t->n_fish) {
                    *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG;
                }
                setup_begin_about(t, (int)slot);
            } else if (!strcmp(sub2, "evolve")) {
                long slot;
                if (!strict_int(val2, &slot) || slot < 0 || slot >= t->n_fish) {
                    *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG;
                }
                fish_t *f = &t->fish[slot];
                /* the ready path needs a paragon-ready fish that is home; the
                   fixture has none, so only this reject form is asserted here. */
                if (f->away || !tank_evo_ready(f)) {
                    *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG;
                }
                setup_begin_evolve_tank(t, (int)slot);
            } else if (!strcmp(sub2, "lab")) {
                if (!progression_lab_owned(t)) {
                    *err = UI_ERR_NOT_OWNED; return UI_ERR_NOT_OWNED;
                }
                setup_begin_lab(t);
            } else {
                *err = UI_ERR_BAD_CMD; return UI_ERR_BAD_CMD;
            }
        }
    } else if (!strcmp(sub, "back") || !strcmp(sub, "next")) {
        if (!setup_active()) { *err = UI_ERR_BUSY; return UI_ERR_BUSY; }
        setup_activate(t, !strcmp(sub, "back") ? SETUP_HIT_BACK : SETUP_HIT_NEXT);
    } else if (!strcmp(sub, "pick") || !strcmp(sub, "color")) {
        long k;
        if (!strict_int(val, &k) || k < 0 || k >= LOOK_N) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
        if (!setup_active()) { *err = UI_ERR_BUSY; return UI_ERR_BUSY; }
        if (!setup_pick(t, (int)k)) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
    } else if (!strcmp(sub, "name") || !strcmp(sub, "text")) {
        /* typed text into the open name page: the whole remainder, spaces and
           UTF-8 kept as-is. */
        if (!setup_active()) { *err = UI_ERR_BUSY; return UI_ERR_BUSY; }
        if (!setup_type_text(t, val)) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
    } else {
        *err = UI_ERR_BAD_CMD; return UI_ERR_BAD_CMD;
    }
    *page = UI_PAGE_SETUP;
    return snap_page(out, cap, UI_PAGE_SETUP);
}

static int act_buy(tank_t *t, const char *arg, char *out, size_t cap,
                   int *page, int *err) {
    if (!*arg) { *err = UI_ERR_BAD_CMD; return UI_ERR_BAD_CMD; }

    char sub[16];
    size_t i = 0;
    const char *p = arg;
    while (*p && *p != ' ' && i < sizeof(sub) - 1) sub[i++] = *p++;
    sub[i] = '\0';
    const char *val = p;
    while (*val == ' ') val++;

    if (!strcmp(sub, "lab")) {
        /* THE FISH LAB unlock: once per tank; refused again if owned, short if broke. */
        if (progression_lab_owned(t)) { *err = UI_ERR_NOT_OWNED; return UI_ERR_NOT_OWNED; }
        if (t->sd_balance < SD_PRICE_LAB) { *err = UI_ERR_SHORT; return UI_ERR_SHORT; }
        if (!progression_lab_buy(t)) { *err = UI_ERR_NOT_OWNED; return UI_ERR_NOT_OWNED; }
    } else if (!strcmp(sub, "breed")) {
        /* SELECTIVE BREEDING unlock: once per tank; refused again if owned, short if broke. */
        if (progression_breed_owned(t)) { *err = UI_ERR_NOT_OWNED; return UI_ERR_NOT_OWNED; }
        if (t->sd_balance < SD_PRICE_BREED) { *err = UI_ERR_SHORT; return UI_ERR_SHORT; }
        if (!progression_breed_buy(t)) { *err = UI_ERR_NOT_OWNED; return UI_ERR_NOT_OWNED; }
    } else if (!strcmp(sub, "fry")) {
        /* a fry from the shop's lucky-dip offer: index 0..FRY_OFFER_N-1. */
        long k;
        if (!strict_int(val, &k) || k < 0 || k >= FRY_OFFER_N) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
        if (!progression_fry_for_sale(t)) { *err = UI_ERR_NOT_OWNED; return UI_ERR_NOT_OWNED; }
        fry_offer_t o;
        progression_fry_offer((int)k, &o);
        if (o.sold) { *err = UI_ERR_NOT_OWNED; return UI_ERR_NOT_OWNED; }
        if (t->sd_balance < SD_PRICE_FRY) { *err = UI_ERR_SHORT; return UI_ERR_SHORT; }
        /* the offer is real, but the tank has no slot yet or a bought fry still
         * owes its welcome: the board cannot deal this second, but it can later
         * - that is a busy state, not an "already owned" one. */
        if (!progression_buy_fry(t, (int)k)) { *err = UI_ERR_BUSY; return UI_ERR_BUSY; }
    } else {
        /* legacy catalogue row: `buy <id>` (the SD_ITEMS rows). */
        long id;
        if (!strict_int(arg, &id) || id < 0 || id >= SD_ITEM_COUNT) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
        if (t->sd_balance < progression_next_price(t, (int)id)) { *err = UI_ERR_SHORT; return UI_ERR_SHORT; }
        if (!progression_buy(t, (int)id)) { *err = UI_ERR_NOT_OWNED; return UI_ERR_NOT_OWNED; }
    }
    progression_settings_changed();
    *page = UI_PAGE_SHOP;
    return snap_page(out, cap, UI_PAGE_SHOP);
}

static int act_bg(tank_t *t, const char *arg, char *out, size_t cap,
                  int *page, int *err) {
    if (!*arg) { *err = UI_ERR_BAD_CMD; return UI_ERR_BAD_CMD; }

    char sub[16];
    size_t i = 0;
    const char *p = arg;
    while (*p && *p != ' ' && i < sizeof(sub) - 1) sub[i++] = *p++;
    sub[i] = '\0';
    const char *val = p;
    while (*val == ' ') val++;

    long bg;
    if (!strict_int(val, &bg) || bg < 0 || bg >= BG_N) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }

    if (!strcmp(sub, "buy")) {
        /* Open Water (0) is free: only the paid rows are sold here. */
        if (bg == BG_OPEN) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
        if (t->sd_balance < SD_PRICE_BG) { *err = UI_ERR_SHORT; return UI_ERR_SHORT; }
        if (!progression_bg_buy(t, (int)bg)) { *err = UI_ERR_NOT_OWNED; return UI_ERR_NOT_OWNED; }
    } else if (!strcmp(sub, "use")) {
        if (!progression_bg_use(t, (int)bg)) { *err = UI_ERR_NOT_OWNED; return UI_ERR_NOT_OWNED; }
    } else {
        *err = UI_ERR_BAD_CMD; return UI_ERR_BAD_CMD;
    }
    progression_settings_changed();
    *page = UI_PAGE_SHOP;
    return snap_page(out, cap, UI_PAGE_SHOP);
}

static int act_breed(tank_t *t, const char *arg, char *out, size_t cap,
                     int *page, int *err) {
    if (!*arg) { *err = UI_ERR_BAD_CMD; return UI_ERR_BAD_CMD; }

    char sub[16];
    size_t i = 0;
    const char *p = arg;
    while (*p && *p != ' ' && i < sizeof(sub) - 1) sub[i++] = *p++;
    sub[i] = '\0';
    const char *val = p;
    while (*val == ' ') val++;

    if (!strcmp(sub, "pair")) {
        long a, b;
        if (!parse_pair_slots(t, val, &a, &b) || a == b) {
            *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG;
        }
        if (!progression_breed_owned(t)) { *err = UI_ERR_NOT_OWNED; return UI_ERR_NOT_OWNED; }
        if (t->sd_balance < SD_PRICE_PAIR) { *err = UI_ERR_SHORT; return UI_ERR_SHORT; }
        /* not grown up, already paired, a fish away or no slot: the progression
         * gate refuses before anything is written back. */
        if (!progression_breed_pair(t, (int)a, (int)b)) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
    } else if (!strcmp(sub, "unpair")) {
        if (*val) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
        if (!progression_breed_unpair(t)) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
    } else {
        *err = UI_ERR_BAD_CMD; return UI_ERR_BAD_CMD;
    }
    progression_settings_changed();
    *page = UI_PAGE_SHOP;
    return snap_page(out, cap, UI_PAGE_SHOP);
}

static int act_shop(tank_t *t, const char *arg, char *out, size_t cap,
                    int *page, int *err) {
    if (!*arg) { *err = UI_ERR_BAD_CMD; return UI_ERR_BAD_CMD; }

    char sub[16];
    size_t i = 0;
    const char *p = arg;
    while (*p && *p != ' ' && i < sizeof(sub) - 1) sub[i++] = *p++;
    sub[i] = '\0';
    const char *val = p;
    while (*val == ' ') val++;

    long id;
    if (!strict_int(val, &id) || id < 0 || id >= SD_ITEM_COUNT) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }

    const uint32_t bit = SD_ITEMS[(int)id].bit;
    const bool crit = (bit & SD_CRIT_BITS) != 0;

    if (!strcmp(sub, "sell")) {
        /* validate before the deal: a critter / a piece not owned leaves the wallet whole */
        if (!tank_decor_owned(t, (int)id)) { *err = UI_ERR_NOT_OWNED; return UI_ERR_NOT_OWNED; }
        if (!progression_sell(t, (int)id)) { *err = UI_ERR_NOT_OWNED; return UI_ERR_NOT_OWNED; }
    } else if (!strcmp(sub, "shelve")) {
        const bool in = crit ? tank_crit_in(t, bit) : tank_decor_in(t, (int)id);
        if (!in) { *err = UI_ERR_NOT_OWNED; return UI_ERR_NOT_OWNED; }
        if (!progression_shelve(t, (int)id)) { *err = UI_ERR_NOT_OWNED; return UI_ERR_NOT_OWNED; }
    } else if (!strcmp(sub, "unshelve")) {
        /* PUT BACK, critters only: a decor has its own placement wizard. */
        if (!crit) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
        if (!(t->sd_unlocks & bit) || !(t->sd_shelved & bit)) { *err = UI_ERR_NOT_OWNED; return UI_ERR_NOT_OWNED; }
        if (!tank_crit_room(t)) { *err = UI_ERR_FULL; return UI_ERR_FULL; }
        if (!progression_unshelve(t, (int)id)) { *err = UI_ERR_NOT_OWNED; return UI_ERR_NOT_OWNED; }
    } else {
        *err = UI_ERR_BAD_CMD; return UI_ERR_BAD_CMD;
    }
    progression_settings_changed();
    *page = UI_PAGE_SHOP;
    return snap_page(out, cap, UI_PAGE_SHOP);
}

static int act_sell(tank_t *t, const char *arg, char *out, size_t cap,
                    int *page, int *err) {
    if (!*arg) { *err = UI_ERR_BAD_CMD; return UI_ERR_BAD_CMD; }
    long slot;
    if (!strict_int(arg, &slot) || slot < 0 || slot >= t->n_fish) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
    if (!progression_fish_sellable(t, (int)slot)) { *err = UI_ERR_NOT_OWNED; return UI_ERR_NOT_OWNED; }
    if (!progression_sell_fish(t, (int)slot)) { *err = UI_ERR_NOT_OWNED; return UI_ERR_NOT_OWNED; }
    *page = UI_PAGE_CARD;
    return ui_state_json_slot(out, cap, UI_PAGE_CARD, (int)slot);
}

static bool on_off(const char *v, bool on, bool off) {
    return (!strcmp(v, "on") && on) || (!strcmp(v, "off") && off);
}

static int act_set(tank_t *t, const char *arg, char *out, size_t cap,
                   int *page, int *err) {
    char key[24];
    size_t i = 0;
    while (*arg && *arg != ' ' && i < sizeof(key) - 1) key[i++] = *arg++;
    key[i] = '\0';
    const char *val = arg;
    while (*val == ' ') val++;

    if (!*key) { *err = UI_ERR_BAD_CMD; return UI_ERR_BAD_CMD; }

    if (!strcmp(key, "light")) {
        if (!on_off(val, true, true)) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
        tank_light_manual_set(t, !strcmp(val, "on"));
    } else if (!strcmp(key, "auto")) {
        if (!on_off(val, true, true)) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
        if (!strcmp(val, "on")) {
            int choice = tank_light_choice(t);
            tank_light_choice_set(t, choice > 0 ? choice : 1);
            tank_light_auto(t);
        } else {
            tank_light_choice_set(t, 0);
            tank_light_auto(t);
        }
    } else if (!strcmp(key, "screen")) {
        if (strcmp(val, "normal") && strcmp(val, "turned")) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
        tank_screen_set(t, !strcmp(val, "turned"));
    } else if (!strcmp(key, "orient")) {
        if (strcmp(val, "lock") && strcmp(val, "unlock")) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
        tank_orient_lock(t, !strcmp(val, "lock"));
    } else if (!strcmp(key, "autofeed")) {
        if (!on_off(val, true, true)) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
        t->autofeed_off = !strcmp(val, "off");
    } else if (!strcmp(key, "trickle")) {
        if (!on_off(val, true, true)) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
        t->trickle_off = !strcmp(val, "off");
    } else if (!strcmp(key, "idle")) {
        long sec;
        if (!strict_int(val, &sec) || sec < LIGHT_IDLE_MIN_S || sec > LIGHT_IDLE_MAX_S) {
            *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG;
        }
        t->light_idle_s = (int)sec;
    } else if (!strcmp(key, "gfx")) {
        long lvl;
        if (!strict_int(val, &lvl) || lvl < RENDER_GFX_LOW || lvl > RENDER_GFX_HIGH) {
            *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG;
        }
        if (ui_port_device_set("gfx", (int)lvl) != 0) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
    } else if (!strcmp(key, "vig")) {
        if (!on_off(val, true, true)) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
        int on = !strcmp(val, "on");
        if (ui_port_device_set("vigoff", on ? 0 : 1) != 0) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
    } else {
        *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG;
    }
    progression_settings_changed();
    *page = UI_PAGE_SETTINGS;
    return snap_page(out, cap, UI_PAGE_SETTINGS);
}

int ui_state_dispatch(tank_t *t, const char *rest, char *out, size_t cap,
                      int *page, int *err) {
    ui_state_bind(t);
    *page = UI_PAGE_TANK;
    *err = UI_OK;
    int rc = UI_ERR_BAD_CMD;
    if (!rest || !*rest) { *err = UI_ERR_BAD_CMD; return UI_ERR_BAD_CMD; }

    char verb[16];
    size_t i = 0;
    while (*rest && *rest != ' ' && i < sizeof(verb) - 1) verb[i++] = *rest++;
    verb[i] = '\0';
    const char *arg = rest;
    while (*arg == ' ') arg++;

    if (!strcmp(verb, "setup")) {
        if (!*arg) { *page = UI_PAGE_SETUP; rc = snap_page(out, cap, UI_PAGE_SETUP); }
        else rc = act_setup(t, arg, out, cap, page, err);
    } else if (!strcmp(verb, "shop")) {
        if (!*arg) { *page = UI_PAGE_SHOP; rc = snap_page(out, cap, UI_PAGE_SHOP); }
        else rc = act_shop(t, arg, out, cap, page, err);
    } else if (!strcmp(verb, "settings")) {
        *page = UI_PAGE_SETTINGS; rc = snap_page(out, cap, UI_PAGE_SETTINGS);
    } else if (!strcmp(verb, "card")) {
        long a, b;
        if (parse_panel_xy(arg, &a, &b)) {           /* `ui card <x> <y>`: card buttons only */
            int act = ui_port_panel_card(t, (int)a, (int)b);
            jb_t jb; jb_init(&jb, out, cap);
            if (act == TOUCH_UI_SPENT) jb_put(&jb, "{\"hit\":0,\"r\":\"spent\"}");
            else if (act == TOUCH_UI_NONE) jb_put(&jb, "{\"hit\":0,\"r\":\"no_hit\"}");
            else {
                const char *bn = btn_name(act);
                if (*bn) jb_put(&jb, "{\"hit\":1,\"act\":%d,\"btn\":\"%s\"}", act, bn);
                else jb_put(&jb, "{\"hit\":1,\"act\":%d}", act);
            }
            *page = UI_PAGE_TANK;
            rc = UI_OK;
            goto dispatched;
        }
        int slot = 0;
        if (*arg) {
            long v;
            if (!strict_int(arg, &v) || v < 0 || v >= t->n_fish) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
            slot = (int)v;
        }
        *page = UI_PAGE_CARD;
        rc = ui_state_json_slot(out, cap, UI_PAGE_CARD, slot);
    } else if (!strcmp(verb, "buy"))  { rc = act_buy(t, arg, out, cap, page, err); }
    else if (!strcmp(verb, "bg"))     { rc = act_bg(t, arg, out, cap, page, err); }
    else if (!strcmp(verb, "breed"))  { rc = act_breed(t, arg, out, cap, page, err); }
    else if (!strcmp(verb, "sell")) { rc = act_sell(t, arg, out, cap, page, err); }
    else if (!strcmp(verb, "set"))  { rc = act_set(t, arg, out, cap, page, err); }
    else if (!strcmp(verb, "feed")) {
        tank_feed(t, TANK_W / 2.0f, 3);
        t->trickle_off = false;
        progression_settings_changed();
        jb_t b; jb_init(&b, out, cap); jb_put(&b, "{}");
        *page = UI_PAGE_TANK;
        rc = UI_OK;
    } else if (!strcmp(verb, "clean")) {
        memset(t->algae, 0, sizeof(t->algae));
        t->algae_acc = 0;
        progression_settings_changed();
        jb_t b; jb_init(&b, out, cap); jb_put(&b, "{}");
        *page = UI_PAGE_TANK;
        rc = UI_OK;
    } else if (!strcmp(verb, "press") || !strcmp(verb, "drag") || !strcmp(verb, "release") ||
               !strcmp(verb, "tap") || !strcmp(verb, "knock")) {
        long x, y;
        if (!parse_panel_xy(arg, &x, &y)) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
        if (!strcmp(verb, "press")) {
            if (!ui_port_panel_press(t, (int)x, (int)y)) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
        } else if (!strcmp(verb, "drag")) {
            if (!ui_port_panel_drag(t, (int)x, (int)y)) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
        } else if (!strcmp(verb, "release")) {
            if (!ui_port_panel_release(t, (int)x, (int)y)) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
        } else if (!strcmp(verb, "tap")) {
            /* one synthetic quick press + release through the common core: the
             * card buttons answer first, then the bare-tank chain (cards, water) */
            ui_port_panel_press(t, (int)x, (int)y);
            ui_port_panel_release(t, (int)x, (int)y);
        } else if (!strcmp(verb, "knock")) {
            ui_port_panel_knock(t, (int)x, (int)y);
        }
        jb_t b; jb_init(&b, out, cap);
        jb_put(&b, "{\"act\":%d}", ui_port_take_action());
        *page = UI_PAGE_TANK;
        rc = UI_OK;
    } else if (!strcmp(verb, "light")) {
        /* the explicit light verb: the phone owns the double-tap judgement;
         * the board settles the light directly, no burst counting. A card or a
         * tool in hand owns the glass: the verdict is spent. */
        jb_t b; jb_init(&b, out, cap);
        if (ui_port_selected_card() >= 0 || t->tool != TOOL_HAND || setup_active()) {
            jb_put(&b, "{\"ignored\":1}");
        } else {
            tank_light_toggle(t);
            jb_put(&b, "{}");
        }
        *page = UI_PAGE_TANK;
        rc = UI_OK;
    } else if (!strcmp(verb, "startle")) {
        /* the explicit spook verb: the App grouped the three taps; the board
         * just spooks the school at the mapped point. A card or a tool in hand
         * owns the glass: the verdict is spent. */
        long x, y;
        if (!parse_panel_xy(arg, &x, &y)) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
        if (ui_port_selected_card() >= 0 || t->tool != TOOL_HAND || setup_active()) {
            jb_t b; jb_init(&b, out, cap);
            jb_put(&b, "{\"ignored\":1}");
        } else {
            if (!ui_port_panel_startle(t, (int)x, (int)y)) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
            jb_t b; jb_init(&b, out, cap);
            jb_put(&b, "{}");
        }
        *page = UI_PAGE_TANK;
        rc = UI_OK;
    } else if (!strcmp(verb, "tool")) {
        const char *v = arg;
        while (*v == ' ') v++;
        int tool;
        if (!strcmp(v, "hand")) tool = TOOL_HAND;
        else if (!strcmp(v, "sponge")) tool = TOOL_SPONGE;
        else if (!strcmp(v, "scissors")) tool = TOOL_SCISSORS;
        else if (!strcmp(v, "breed")) tool = TOOL_BREED;
        else { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
        ui_port_set_tool(t, tool);
        if (tool == TOOL_BREED) render_breed_tool_up(t);
        jb_t b; jb_init(&b, out, cap); jb_put(&b, "{}");
        *page = UI_PAGE_TANK;
        rc = UI_OK;
    } else if (!strcmp(verb, "touch")) {
        /* `touch <panel_x> <panel_y>`: a tap from the phone's tank view. Panel
         * integers 0..239; the port maps to world space and performs one
         * synthetic press, held a frame and released. */
        const char *p = arg;
        while (*p == ' ') p++;
        const char *qx = p;
        while (*p && *p != ' ') p++;
        char xtok[16];
        size_t nx = (size_t)(p - qx);
        if (nx >= sizeof xtok) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
        memcpy(xtok, qx, nx); xtok[nx] = '\0';
        while (*p == ' ') p++;
        const char *qy = p;
        while (*p && *p != ' ') p++;
        char ytok[16];
        size_t ny = (size_t)(p - qy);
        if (ny >= sizeof ytok) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
        memcpy(ytok, qy, ny); ytok[ny] = '\0';
        if (*p) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }   /* trailing garbage */
        long x, y;
        if (!strict_int(xtok, &x) || !strict_int(ytok, &y) ||
            x < 0 || x > 239 || y < 0 || y > 239) {
            *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG;
        }
        if (!ui_port_panel_tap(t, (int)x, (int)y)) { *err = UI_ERR_BAD_ARG; return UI_ERR_BAD_ARG; }
        jb_t b; jb_init(&b, out, cap); jb_put(&b, "{}");
        *page = UI_PAGE_TANK;
        rc = UI_OK;
    }

dispatched:
    if (rc != UI_OK && *err == UI_OK) *err = rc;
    return rc;
}

/* ---- framing tokens ---- */

const char *ui_page_name(int which) {
    switch (which) {
        case UI_PAGE_SETUP:    return "setup";
        case UI_PAGE_SHOP:     return "shop";
        case UI_PAGE_SETTINGS: return "settings";
        case UI_PAGE_CARD:     return "card";
        case UI_PAGE_TANK:     return "tank";
        default:               return "?";
    }
}

const char *ui_err_token(int code) {
    switch (code) {
        case UI_ERR_BAD_CMD:   return "bad_cmd";
        case UI_ERR_BAD_ARG:   return "bad_arg";
        case UI_ERR_SHORT:     return "short";
        case UI_ERR_NOT_OWNED: return "not_owned";
        case UI_ERR_BUSY:      return "busy";
        case UI_ERR_BIG:       return "big";
        case UI_ERR_FULL:      return "full";
        default:               return "bad_cmd";
    }
}
