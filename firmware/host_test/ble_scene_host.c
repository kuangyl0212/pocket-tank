/* ble_scene_host.c — host test for the BLE scene frame packers (Task E1).
 *   cc -O1 -std=c11 -o ble_scene_host ble_scene_host.c ../main/ble_scene.c && ./ble_scene_host
 * Pins the exact byte layout the Android SceneParser (E2) unpacks: little-endian,
 * motion frame at 10 Hz ('M'), slow snapshot at 1 Hz ('S').
 */
#include <stdio.h>
#include <string.h>
#include "../main/ble_scene.h"

static int fails;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n", (msg)); fails++; } } while (0)
#define CHECK_U8(off, want, msg) do { if (buf[off] != (want)) { printf("FAIL: %s (buf[%d]=%u want %u)\n", (msg), (off), buf[off], (unsigned)(want)); fails++; } } while (0)
#define CHECK_LE16(off, want, msg) do { uint16_t _g = (uint16_t)(buf[off] | buf[off+1] << 8); if (_g != (want)) { printf("FAIL: %s (got %u want %u)\n", (msg), _g, (want)); fails++; } } while (0)
#define CHECK_LE32(off, want, msg) do { uint32_t _g = (uint32_t)buf[off] | (uint32_t)buf[off+1] << 8 | (uint32_t)buf[off+2] << 16 | (uint32_t)buf[off+3] << 24; if (_g != (want)) { printf("FAIL: %s (got %lu want %lu)\n", (msg), (unsigned long)_g, (unsigned long)(want)); fails++; } } while (0)

static uint8_t buf[256];
static int len;

/* ---- motion frame: header 'M' ver1, 10 B per fish, 4 B per pellet ---- */
static void test_motion_two_fish(void) {
    scene_fish_motion_t f[2] = {
        { .x = 120, .y = 300, .facing = 1, .beat = 1.0472f, .pitch_b = -12.0f, .speed = 42.0f, .size = 1.25f, .gdepth = 3 },
        { .x = 400, .y = 80,  .facing = -1, .beat = 0.0f,    .pitch_b = 30.0f,  .speed = 255.0f, .size = 0.5f,  .gdepth = 1 },
    };
    scene_pellet_t p[1] = { { .x = 33, .y = 200 } };
    ble_scene_motion(buf, (int)sizeof buf, &len, f, 2, p, 1);
    CHECK(len == 4 + 2 * SCENE_FISH_REC + 1 * SCENE_PELLET_REC, "motion length = header + recs");
    CHECK(buf[0] == 'M', "motion magic");
    CHECK_U8(1, 1, "motion version");
    CHECK_U8(2, 2, "n_fish");
    CHECK_U8(3, 1, "n_pellets");
    CHECK_LE16(4, 120, "fish0 x le16");
    CHECK_LE16(6, 300, "fish0 y le16");
    CHECK_U8(8, 1, "fish0 facing");
    CHECK_U8(9, (uint8_t)(1.0472f / 6.2831853f * 255.0f + 0.5f), "fish0 beat normalized to 0..255");
    CHECK_U8(10, (uint8_t)(128 - 12), "fish0 pitch_b -12 deg -> 128-12");
    CHECK_U8(11, 42, "fish0 speed");
    CHECK_U8(12, (uint8_t)(1.25f * 64.0f + 0.5f), "fish0 size x64");
    CHECK_U8(13, 3, "fish0 gdepth");
    CHECK_LE16(4 + SCENE_FISH_REC, 400, "fish1 x");
    CHECK_U8(4 + SCENE_FISH_REC + 8, (uint8_t)(0.5f * 64.0f + 0.5f), "fish1 size x64");
    CHECK_LE16(4 + 2 * SCENE_FISH_REC, 33, "pellet0 x");
    CHECK_LE16(4 + 2 * SCENE_FISH_REC + 2, 200, "pellet0 y");
}

/* clamps: facing folds to +1, oversized values saturate, negative size floors */
static void test_motion_clamps(void) {
    scene_fish_motion_t f[1] = { { .x = 60000, .y = 7, .facing = 0, .beat = 99.0f, .pitch_b = -200.0f, .speed = -5.0f, .size = 0.1f, .gdepth = 9 } };
    ble_scene_motion(buf, (int)sizeof buf, &len, f, 1, NULL, 0);
    CHECK_U8(2, 1, "n_fish 1");
    CHECK_U8(3, 0, "n_pellets 0");
    CHECK_LE16(4, 60000, "x round-trips u16 unsaturated");
    CHECK_U8(8, 1, "facing 0 folds to +1");
    CHECK_U8(9, 255, "beat saturates high");
    CHECK_U8(10, 0, "pitch saturates low");
    CHECK_U8(11, 0, "speed floors at 0");
    CHECK(len == 4 + SCENE_FISH_REC, "no pellet bytes for empty list");
}

/* small cap: header still intact, no overrun */
static void test_motion_cap(void) {
    scene_fish_motion_t f[3] = { { .x = 1, .y = 2, .facing = 1, .beat = 0, .pitch_b = 0, .speed = 0, .size = 1, .gdepth = 0 },
                                 { .x = 3, .y = 4, .facing = 1, .beat = 0, .pitch_b = 0, .speed = 0, .size = 1, .gdepth = 0 },
                                 { .x = 5, .y = 6, .facing = 1, .beat = 0, .pitch_b = 0, .speed = 0, .size = 1, .gdepth = 0 } };
    ble_scene_motion(buf, 4 + 2 * SCENE_FISH_REC, &len, f, 3, NULL, 0);   /* only room for 2 */
    CHECK_U8(2, 2, "cap truncates the fish list, keeps the header honest");
}

/* ---- slow snapshot: header 'S' ver1 + env + per-fish 24 B + decor ---- */
static void test_slow_shape(void) {
    scene_fish_look_t lf[2] = {
        { .color = 0x102030, .fin = 0x445566, .accent = 0x778899, .shape = 1, .fins = 2, .pattern = 3,
          .body_l = 9, .body_h = 5, .finl = { 10, 11, 12 }, .name = "mira", .stage = 2 },
        { .color = 0x000001, .fin = 0, .accent = 0, .shape = 0, .fins = 0, .pattern = 0,
          .body_l = 0, .body_h = 0, .finl = { 0, 0, 0 }, .name = "", .stage = 0 },
    };
    scene_slow_t s = { .n_fish = 2, .bg = 5, .light = 1, .trickle = 1, .algae = 63,
                       .setup_pending = 1, .setup_page = 2,
                       .decor_x = { 120, 240, 0, 360, 0 }, .fish = lf };
    ble_scene_slow(buf, (int)sizeof buf, &len, &s);
    CHECK(buf[0] == 'S', "slow magic");
    CHECK_U8(1, 1, "slow version");
    CHECK_U8(2, 2, "slow n_fish");
    CHECK_U8(3, 5, "bg");
    CHECK_U8(4, 1, "light");
    CHECK_U8(5, 1, "trickle");
    CHECK_U8(6, 1, "setup_pending");
    CHECK_U8(7, 2, "setup_page");
    CHECK_LE32(8, 0x102030, "fish0 color le32");
    CHECK_LE32(12, 0x445566, "fish0 fin le32");
    CHECK_LE32(16, 0x778899, "fish0 accent le32");
    CHECK_U8(20, 1, "fish0 shape");
    CHECK_U8(21, 2, "fish0 fins");
    CHECK_U8(22, 3, "fish0 pattern");
    CHECK(memcmp(buf + SCENE_SLOW_HEAD + SCENE_LOOK_NAME_OFF, "mira", 4) == 0, "fish0 name at its record's name offset");
    /* decor block after the two fish records */
    int d = SCENE_SLOW_HEAD + 2 * SCENE_FISH_LOOK_REC;
    CHECK_LE16(d, 120, "decor plant x");
    CHECK_LE16(d + 2, 240, "decor castle x");
    CHECK_LE16(d + 4, 0, "decor coral absent");
    CHECK_LE16(d + 6, 360, "decor cluster x");
    CHECK_LE16(d + 8, 0, "decor pumpkin absent");
    CHECK_U8(d + 10, 63, "algae summary");
    CHECK(len == d + 11, "slow length = head + looks + decor + algae");
}

int main(void) {
    test_motion_two_fish();
    test_motion_clamps();
    test_motion_cap();
    test_slow_shape();
    if (fails) { printf("ble_scene_host FAIL (%d)\n", fails); return 1; }
    printf("ble_scene_host PASS\n");
    return 0;
}
