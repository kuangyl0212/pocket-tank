/* selftest_render448.c — headless golden for the companion's 448×448 renderer.
 *
 * Builds the same deterministic two-fish tank the Android JNI fixture
 * (native_tank.cpp: nativeFixtureState) constructs, renders one frame through
 * the real common/render.c render_tank at 448×448, and prints the FNV-1a hash
 * over the little-endian RGB565 pixels. The Android JNI hash for the same
 * fixture must match this number byte for byte; a mismatch means a platform
 * stub or a build define differs between host and device, not a renderer bug.
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "tank.h"
#include "render.h"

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
    static uint16_t fb[TANK_W * TANK_H];
    tank_t t;
    build_fixture(&t);
    render_tank(&t, fb, TANK_W);
    const uint32_t h = fnv1a_frame(fb, TANK_W * TANK_H);
    printf("sizeof(tank_t)=%zu\n", sizeof(tank_t));
    printf("FNV=0x%08x\n", h);
    return 0;
}
