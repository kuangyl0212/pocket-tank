/* tank_snapshot.c — byte-exact tank_t snapshot codec (common/tank_snapshot.h).
 *
 * V3: raw tank_t -> zero-run RLE -> FNV-1a over the raw bytes in the header.
 * No miniz, no allocation: the board's deflate workspace was ~100 KB against a
 * 62 KB largest free block, while the RLE walks two pointers over static
 * buffers. The two-fish fixture is ~1.4 KB. The phone inflates the exact bytes
 * back, so render.c draws the same frame as the host golden.
 */
#include "tank_snapshot.h"

#include <string.h>

#define FNV1A_OFFSET 2166136261u
#define FNV1A_PRIME  16777619u

static uint32_t fnv1a(const uint8_t *p, size_t n) {
    uint32_t h = FNV1A_OFFSET;
    for (size_t i = 0; i < n; i++) {
        h ^= p[i];
        h *= FNV1A_PRIME;
    }
    return h;
}

static void put_le16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static uint16_t get_le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t get_le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

size_t tank_snapshot_encode(const tank_t *t, uint8_t *out, size_t cap) {
    if (!t || !out) return 0;

    const uint8_t *raw = (const uint8_t *)t;
    const size_t raw_n = sizeof(tank_t);
    if (raw_n > 0xFFFFu) return 0;
    if (cap < TANK_SNAPSHOT_HEAD + 1) return 0;

    out[0] = 'P'; out[1] = 'T'; out[2] = 'K'; out[3] = '1';
    put_le16(out + 4, TANK_SNAPSHOT_VERSION);
    put_le16(out + 6, (uint16_t)raw_n);
    put_le32(out + 8, fnv1a(raw, raw_n));

    size_t o = TANK_SNAPSHOT_HEAD;
    size_t i = 0;
    while (i < raw_n) {
        if (raw[i] == 0) {
            size_t run = 1;
            while (i + run < raw_n && raw[i + run] == 0) run++;
            if (o + 2 > cap) return 0;
            out[o++] = 0;
            if (run < 255) {
                out[o++] = (uint8_t)run;
            } else {
                if (o + 3 > cap) return 0;
                out[o++] = 0xFF;
                put_le16(out + o, (uint16_t)run);
                o += 2;
            }
            i += run;
        } else {
            if (o + 1 > cap) return 0;
            out[o++] = raw[i++];
        }
    }
    return o;
}

bool tank_snapshot_decode(const uint8_t *in, size_t n, tank_t *out) {
    if (!in || !out || n < TANK_SNAPSHOT_HEAD + 1) return false;

    if (in[0] != 'P' || in[1] != 'T' || in[2] != 'K' || in[3] != '1') return false;
    if (get_le16(in + 4) != TANK_SNAPSHOT_VERSION) return false;

    uint16_t raw_size = get_le16(in + 6);
    if (raw_size != sizeof(tank_t)) return false;             /* layout mismatch: refuse */
    uint32_t want_hash = get_le32(in + 8);

    uint8_t *dst = (uint8_t *)out;
    size_t o = 0;
    size_t i = TANK_SNAPSHOT_HEAD;
    while (o < raw_size) {
        if (i >= n) return false;
        uint8_t tok = in[i++];
        if (tok == 0) {
            if (i >= n) return false;
            size_t run = in[i++];
            if (run == 0xFF) {
                if (i + 2 > n) return false;
                run = get_le16(in + i);
                i += 2;
            }
            if (run == 0 || run > raw_size - o) return false;
            memset(dst + o, 0, run);
            o += run;
        } else {
            dst[o++] = tok;
        }
    }
    if (i != n) return false;                                  /* trailing bytes: refuse */
    return fnv1a(dst, raw_size) == want_hash;
}
