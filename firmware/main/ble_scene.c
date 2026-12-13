/* ble_scene.c — the BLE scene mirror frame packers (Task E1; shape pinned by the host test).
 * Layout contract lives in ble_scene.h; the Android SceneParser unpacks exactly this.
 */
#include "ble_scene.h"

#include <string.h>

static void put_le16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put_le32(uint8_t *p, uint32_t v) { put_le16(p, (uint16_t)v); put_le16(p + 2, (uint16_t)(v >> 16)); }

static uint8_t clamp_u8(float v) {
    if (v <= 0) return 0;
    if (v >= 255) return 255;
    return (uint8_t)(v + 0.5f);
}

void ble_scene_motion(uint8_t *out, int cap, int *len,
                      const scene_fish_motion_t *fish, int n_fish,
                      const scene_pellet_t *pellets, int n_pellets) {
    int n = 0, np = 0;
    if (cap >= 4) {
        out[0] = 'M'; out[1] = 1; out[2] = 0; out[3] = 0;
        int pos = 4;
        for (int i = 0; i < n_fish; i++) {
            if (pos + SCENE_FISH_REC > cap) break;
            const scene_fish_motion_t *f = &fish[i];
            put_le16(out + pos, f->x); pos += 2;
            put_le16(out + pos, f->y); pos += 2;
            out[pos++] = f->facing < 0 ? (uint8_t)255 : (uint8_t)1;   /* 0 folds to +1 */
            float b = f->beat; if (b < 0) b = 0; if (b > 6.2831853f) b = 6.2831853f;
            out[pos++] = clamp_u8(b / 6.2831853f * 255.0f);
            float pb = f->pitch_b; if (pb < -128) pb = -128; if (pb > 127) pb = 127;
            out[pos++] = (uint8_t)(128 + (int)pb);
            out[pos++] = clamp_u8(f->speed);
            out[pos++] = clamp_u8(f->size * 64.0f);
            out[pos++] = f->gdepth;
            n++;
        }
        for (int i = 0; i < n_pellets; i++) {
            if (pos + SCENE_PELLET_REC > cap) break;
            put_le16(out + pos, pellets[i].x); pos += 2;
            put_le16(out + pos, pellets[i].y); pos += 2;
            np++;
        }
        out[2] = (uint8_t)n; out[3] = (uint8_t)np;
        if (len) *len = pos;
    } else if (len) *len = 0;
}

void ble_scene_slow(uint8_t *out, int cap, int *len, const scene_slow_t *s) {
    if (cap < SCENE_SLOW_HEAD) { if (len) *len = 0; return; }
    int pos = 0;
    out[pos++] = 'S'; out[pos++] = 1;
    int nf_slot = pos; out[pos++] = 0;                               /* patched below */
    out[pos++] = s->bg; out[pos++] = s->light; out[pos++] = s->trickle;
    out[pos++] = (uint8_t)(s->setup_pending ? 1 : 0);
    out[pos++] = (uint8_t)s->setup_page;
    int n = 0;
    for (int i = 0; i < s->n_fish; i++) {
        if (pos + SCENE_FISH_LOOK_REC > cap) break;
        const scene_fish_look_t *f = &s->fish[i];
        put_le32(out + pos, f->color); pos += 4;
        put_le32(out + pos, f->fin); pos += 4;
        put_le32(out + pos, f->accent); pos += 4;
        out[pos++] = f->shape; out[pos++] = f->fins; out[pos++] = f->pattern;
        out[pos++] = f->body_l; out[pos++] = f->body_h;
        out[pos++] = f->finl[0]; out[pos++] = f->finl[1]; out[pos++] = f->finl[2];
        /* name: copy up to NAME_MAX bytes, truncating on a rune boundary (UTF-8
         * continuation bytes are 0b10xxxxxx — never end mid-rune) */
        int nl = 0;
        while (nl < SCENE_NAME_MAX && f->name[nl]) nl++;
        while (nl > 0 && (f->name[nl - 1] & 0xC0) == 0x80) nl--;      /* drop split tail */
        memcpy(out + pos, f->name, (size_t)nl);
        memset(out + pos + nl, 0, (size_t)(SCENE_NAME_MAX - nl));
        pos += SCENE_NAME_MAX;
        out[pos++] = f->stage;
        n++;
    }
    int dn = 0;
    for (int i = 0; i < 5; i++) {
        if (pos + 2 > cap) break;
        put_le16(out + pos, s->decor_x[i]); pos += 2;
        dn++;
    }
    if (pos + 1 <= cap) out[pos++] = s->algae;
    out[nf_slot] = (uint8_t)n;
    (void)dn;
    if (len) *len = pos;
}
