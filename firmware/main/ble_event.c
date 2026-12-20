/* ble_event.c — compact BLE event lines and the notice heartbeat state machine
 * (Task 1; shape pinned by the host test). A notice outlives NOTICE_UP_S only
 * when it waits for a tap (MODEL_DAMAGED, WRONG_BOARD): its remaining time goes
 * negative, and the line carries -1.00 so the app shows no countdown.
 */
#include "ble_event.h"

#include <stdio.h>
#include <string.h>

#define BLE_EVENT_LEFT_MIN      0.20f          /* floor the clamped remaining time shows */
#define BLE_EVENT_LEFT_MAX      NOTICE_UP_S
#define BLE_EVENT_HEARTBEAT_US  1000000         /* same notice re-sent once a second */

int ble_event_sd(char *buf, int cap, int n) {
    if (buf == NULL || cap <= 0) return 0;
    int wrote = snprintf(buf, (size_t)cap, "{\"e\":\"sd\",\"n\":%d}\n", n);
    if (wrote < 0 || wrote >= cap) { buf[0] = '\0'; return 0; }
    return wrote;
}

int ble_event_notice(char *buf, int cap, int kind, int fish, uint32_t bit, float left_s) {
    if (buf == NULL || cap <= 0) return 0;
    float l;
    if (left_s < 0) {
        l = -1.00f;                            /* held for a tap: no countdown on the app */
    } else {
        l = left_s;
        if (l < BLE_EVENT_LEFT_MIN) l = BLE_EVENT_LEFT_MIN;
        if (l > BLE_EVENT_LEFT_MAX) l = BLE_EVENT_LEFT_MAX;
    }
    int wrote = snprintf(buf, (size_t)cap,
                         "{\"e\":\"nt\",\"k\":%d,\"f\":%d,\"b\":%u,\"l\":%.2f}\n",
                         kind, fish, (unsigned int)bit, l);
    if (wrote < 0 || wrote >= cap) { buf[0] = '\0'; return 0; }
    return wrote;
}

int ble_event_notice_gone(char *buf, int cap) {
    if (buf == NULL || cap <= 0) return 0;
    int wrote = snprintf(buf, (size_t)cap, "{\"e\":\"nx\"}\n");
    if (wrote < 0 || wrote >= cap) { buf[0] = '\0'; return 0; }
    return wrote;
}

int ble_event_sound(char *buf, int cap, const char *name, int pitch, int gain, bool stop) {
    if (buf == NULL || cap <= 0) return 0;
    int nl = 0;
    if (name != NULL) while (name[nl] != '\0') nl++;
    if (nl < 1 || nl > 24) { buf[0] = '\0'; return 0; }
    for (int i = 0; i < nl; i++) {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) { buf[0] = '\0'; return 0; }
    }
    int wrote;
    if (stop) wrote = snprintf(buf, (size_t)cap, "{\"e\":\"snd\",\"n\":\"%s\",\"stop\":1}\n", name);
    else {
        if (pitch <= 0) pitch = 256;
        if (gain < 0) gain = 256;
        wrote = snprintf(buf, (size_t)cap, "{\"e\":\"snd\",\"n\":\"%s\",\"p\":%d,\"g\":%d}\n", name, pitch, gain);
    }
    if (wrote < 0 || wrote >= cap) { buf[0] = '\0'; return 0; }
    return wrote;
}

int ble_event_notice_step(ble_event_notice_state_t *st, const notice_t *nt,
                          int64_t now_us, char *buf, int cap) {
    if (st == NULL) return 0;

    if (nt == NULL) {
        if (!st->up) return 0;                 /* nothing was up: no nx to send */
        int wrote = ble_event_notice_gone(buf, cap);
        if (wrote == 0) return 0;               /* cap too small: hold the state, retry next tick */
        st->up = false;
        st->has_sent = false;
        return wrote;
    }

    bool same = st->has_sent && st->up &&
                st->kind == nt->kind && st->fish == nt->fish && st->bit == nt->bit;
    if (same && now_us - st->last_us < BLE_EVENT_HEARTBEAT_US)
        return 0;                              /* inside the heartbeat window: stay quiet */

    float left_s = NOTICE_UP_S - nt->age;
    int wrote = ble_event_notice(buf, cap, nt->kind, nt->fish, nt->bit, left_s);
    if (wrote == 0) return 0;                   /* cap too small: hold the state, retry next tick */

    st->up = true;
    st->has_sent = true;
    st->kind = nt->kind;
    st->fish = nt->fish;
    st->bit = nt->bit;
    st->last_us = now_us;
    return wrote;
}

#define BLE_UI_HEARTBEAT_US 1000000         /* same ui state re-sent once a second */

int ble_event_ui_step(ble_event_ui_state_t *st, int sel, int tool, const char *modal,
                      bool pill, bool lock, bool night, const setup_view_t *setup,
                      int64_t now_us, char *buf, int cap,
                      const int *octo, int octo_n,
                      const int *breed, int breed_n) {
    if (st == NULL) return 0;
    if (modal == NULL) modal = "";

    setup_view_t sv;
    if (setup) sv = *setup;
    else { memset(&sv, 0, sizeof sv); sv.page = -1; }

    int oct[OCTO_MIRROR_N];
    for (int i = 0; i < OCTO_MIRROR_N; i++) {
        oct[i] = (octo != NULL && i < octo_n) ? octo[i] : 0;
    }
    int br[BREED_MIRROR_N];
    for (int i = 0; i < BREED_MIRROR_N; i++) {
        br[i] = (breed != NULL && i < breed_n) ? breed[i] : 0;
    }

    bool same = st->has_sent && st->sel == sel && st->tool == tool &&
                st->pill == pill && st->lock == lock && st->night == night &&
                st->modal && strcmp(st->modal, modal) == 0 &&
                st->setup.page == sv.page && memcmp(&st->setup, &sv, sizeof sv) == 0 &&
                memcmp(st->octo, oct, sizeof oct) == 0 &&
                memcmp(st->breed, br, sizeof br) == 0;
    if (same && now_us - st->last_us < BLE_UI_HEARTBEAT_US) return 0;

    /* prefix + existing setup array; the octo array is appended at the line end. */
    int wrote = snprintf(buf, (size_t)cap,
        "{\"t\":\"ui\",\"sel\":%d,\"tool\":%d,\"modal\":\"%s\",\"pill\":%d,\"lock\":%d,\"night\":%d,\"setup\":[%d,%d,%d,%d,%d,%d,%d,%u]",
        sel, tool, modal, pill ? 1 : 0, lock ? 1 : 0, night ? 1 : 0,
        sv.page, sv.slot, sv.kbd, sv.typed, sv.kb_page, sv.can_undo, sv.st_axis,
        (unsigned)sv.note_until_ms);
    if (wrote < 0 || wrote >= cap) { buf[0] = '\0'; return 0; }

    int off = wrote;
    int app = snprintf(buf + off, (size_t)cap - (size_t)off, ",\"octo\":[");
    if (app < 0 || app >= cap - off) { buf[0] = '\0'; return 0; }
    off += app;
    for (int i = 0; i < OCTO_MIRROR_N; i++) {
        int k = snprintf(buf + off, (size_t)cap - (size_t)off, "%s%d",
                         i ? "," : "", oct[i]);
        if (k < 0 || k >= cap - off) { buf[0] = '\0'; return 0; }
        off += k;
    }
    int close_octo = snprintf(buf + off, (size_t)cap - (size_t)off, "]");
    if (close_octo < 0 || close_octo >= cap - off) { buf[0] = '\0'; return 0; }
    off += close_octo;
    int appb = snprintf(buf + off, (size_t)cap - (size_t)off, ",\"breed\":[");
    if (appb < 0 || appb >= cap - off) { buf[0] = '\0'; return 0; }
    off += appb;
    for (int i = 0; i < BREED_MIRROR_N; i++) {
        int k = snprintf(buf + off, (size_t)cap - (size_t)off, "%s%d",
                         i ? "," : "", br[i]);
        if (k < 0 || k >= cap - off) { buf[0] = '\0'; return 0; }
        off += k;
    }
    int close = snprintf(buf + off, (size_t)cap - (size_t)off, "]}\n");
    if (close < 0 || close >= cap - off) { buf[0] = '\0'; return 0; }
    off += close;

    st->has_sent = true;
    st->sel = sel;
    st->tool = tool;
    st->modal = modal;
    st->pill = pill;
    st->lock = lock;
    st->night = night;
    st->setup = sv;
    memcpy(st->octo, oct, sizeof oct);
    memcpy(st->breed, br, sizeof br);
    st->last_us = now_us;
    return off;
}
