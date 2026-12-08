/* ble_scene.h — the BLE scene mirror frames (Task E1).
 * Pure C packers, no IDF deps; host-tested by firmware/host_test/ble_scene_host.c.
 * This byte layout IS the Android SceneParser's contract (Task E2): little-endian,
 * motion frame 'M' at ~10 Hz (swimming state), slow snapshot 'S' at 1 Hz / on change
 * (looks, environment, setup mirror). Coordinates are the tank's own px space.
 */
#ifndef BLE_SCENE_H
#define BLE_SCENE_H

#include <stdint.h>

/* ---- frame layout constants (shared with the app; never renumber, only append) ---- */
#define SCENE_FISH_REC      10    /* motion: x2 y2 facing1 beat1 pitch1 speed1 size1 gdepth1 pad1 */
#define SCENE_PELLET_REC    4     /* x2 y2 */
#define SCENE_SLOW_HEAD     8     /* magic ver n_fish bg light trickle setup_pending setup_page */
#define SCENE_FISH_LOOK_REC 29    /* color4 fin4 accent4 shape1 fins1 pattern1 body_l1 body_h1 finl3 name8 stage1 */
#define SCENE_LOOK_NAME_OFF 20    /* name's offset inside a look record */
#define SCENE_NAME_MAX      8     /* UTF-8 bytes carried for a fish's name (truncated, never split mid-rune) */

typedef struct {
    uint16_t x, y;      /* tank px */
    int8_t   facing;    /* +1 right / -1 left (0 folds to +1) */
    float    beat;      /* tail beat phase, radians; normalized to 0..255 over 2π */
    float    pitch_b;   /* body pitch, degrees; biased 128 in a byte */
    float    speed;     /* px/s; clamped 0..255 */
    float    size;      /* ~1.0; stored x64, clamped 0..255 */
    uint8_t  gdepth;    /* swim depth layer */
} scene_fish_motion_t;

typedef struct { uint16_t x, y; } scene_pellet_t;

typedef struct {
    uint32_t color, fin, accent;   /* 0xRRGGBB as the render uses */
    uint8_t  shape, fins, pattern; /* gene enums as-is */
    uint8_t  body_l, body_h;       /* BODY_Q stretched values (0 = the shape's own) */
    uint8_t  finl[3];              /* FINL_Q fin lengths */
    char     name[SCENE_NAME_MAX]; /* UTF-8, truncated on a rune boundary, NUL-free */
    uint8_t  stage;                /* stage_t as-is */
} scene_fish_look_t;

typedef struct {
    int      n_fish;
    uint8_t  bg, light, trickle, algae;   /* env summary; algae = 0..100 % cover */
    int      setup_pending;               /* first-run flow waiting */
    int8_t   setup_page;                  /* setup.c s_page (-1 = none up) */
    uint16_t decor_x[5];                  /* plant castle coral cluster pumpkin; 0 = absent */
    const scene_fish_look_t *fish;
} scene_slow_t;

/* Motion frame: header + n_fish records + n_pellet records. cap too small
 * truncates the lists but the header always counts what actually fit. */
void ble_scene_motion(uint8_t *out, int cap, int *len,
                      const scene_fish_motion_t *fish, int n_fish,
                      const scene_pellet_t *pellets, int n_pellets);

/* Slow snapshot: header + per-fish look records + decor block + algae byte. */
void ble_scene_slow(uint8_t *out, int cap, int *len, const scene_slow_t *s);

#endif
