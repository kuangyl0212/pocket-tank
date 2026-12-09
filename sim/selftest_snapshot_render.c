/* selftest_snapshot_render.c — V3 RLE snapshot must reproduce the exact 448 render.
 *
 * Builds the deterministic two-fish fixture, encodes it through
 * tank_snapshot_encode/decode, asserts the decoded tank_t is byte-identical,
 * then renders both tanks through the real render_tank and asserts the FNV
 * hashes match the host golden 0xfc3796e5.
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "tank.h"
#include "render.h"
#include "tank_snapshot.h"

static void build_fixture(tank_t *t) {
    memset(t, 0, sizeof *t);
    tank_init(t, 20261208u);
    tank_make_fish(t, 0, 0, 0.5f, 0.5f, STAGE_ADULT);
    t->n_fish = 1;
    tank_make_fish(t, 1, 1, 0.5f, 0.5f, STAGE_ADULT);
    t->n_fish = 2;
    tank_ensure_ids(t);
}

static uint32_t fnv1a_frame(const uint16_t *fb, int pixels) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < pixels; ++i) {
        const uint16_t px = fb[i];
        h = (h ^ (uint32_t)(px & 0xFFu)) * 16777619u;
        h = (h ^ (uint32_t)(px >> 8)) * 16777619u;
    }
    return h;
}

int main(void) {
    static uint16_t fb_a[TANK_W * TANK_H], fb_b[TANK_W * TANK_H];
    tank_t src, dst;
    uint8_t frame[TANK_SNAPSHOT_FRAME_CAP];
    build_fixture(&src);

    size_t n = tank_snapshot_encode(&src, frame, sizeof frame);
    if (!n) { printf("FAIL: encode returned 0\n"); return 1; }
    printf("fixture: raw=%zu encoded=%zu chunks=%d cap=%zu\n", sizeof src, n,
           (int)((n + TANK_CHUNK_PAYLOAD_MAX - 1) / TANK_CHUNK_PAYLOAD_MAX),
           (size_t)TANK_SNAPSHOT_FRAME_CAP);
    if (!tank_snapshot_decode(frame, n, &dst)) { printf("FAIL: decode\n"); return 1; }
    if (memcmp(&src, &dst, sizeof src) != 0) { printf("FAIL: round-trip bytes differ\n"); return 1; }

    render_tank(&src, fb_a, TANK_W);
    uint32_t ha = fnv1a_frame(fb_a, TANK_W * TANK_H);
    render_tank(&dst, fb_b, TANK_W);
    uint32_t hb = fnv1a_frame(fb_b, TANK_W * TANK_H);
    printf("src FNV=0x%08x decoded FNV=0x%08x\n", ha, hb);
    if (ha != 0xfc3796e5u || hb != ha) { printf("FAIL: render golden\n"); return 1; }
    printf("snapshot_render PASS\n");
    return 0;
}
