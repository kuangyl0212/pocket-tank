/* tank_snapshot.c — byte-exact tank_t snapshot codec (common/tank_snapshot.h).
 *
 * Raw tank_t -> FNV-1a hash -> one-shot zlib stream (miniz, level 6, windowBits
 * 15; a plain zlib stream, java.util.zip.Inflater reads it directly). The frame
 * layout and chunk wire format are pinned in the header; all multi-byte fields
 * are written little-endian explicitly, so the host's endianness never matters.
 */
#include "tank_snapshot.h"

#include <string.h>
#include "miniz.h"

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

    const size_t raw = sizeof(tank_t);
    if (raw > 0xFFFFu) return 0;                              /* raw_size travels as u16 LE */

    /* Same shared bound the firmware's frame buffer is sized from (header). */
    size_t bound = TANK_SNAPSHOT_ZLIB_BOUND(raw);
    if (cap < TANK_SNAPSHOT_HEAD + bound) return 0;            /* overflow: no partial frame */

    uint32_t hash = fnv1a((const uint8_t *)t, raw);
    out[0] = 'P'; out[1] = 'T'; out[2] = 'K'; out[3] = '1';
    put_le16(out + 4, TANK_SNAPSHOT_VERSION);
    put_le16(out + 6, (uint16_t)raw);
    put_le32(out + 8, hash);

    mz_ulong dest_len = (mz_ulong)bound;
    int rc = mz_compress2(out + TANK_SNAPSHOT_HEAD, &dest_len,
                           (const uint8_t *)t, (mz_ulong)raw, 6);
    if (rc != MZ_OK) return 0;
    return TANK_SNAPSHOT_HEAD + (size_t)dest_len;
}

bool tank_snapshot_decode(const uint8_t *in, size_t n, tank_t *out) {
    if (!in || !out || n < TANK_SNAPSHOT_HEAD) return false;

    if (in[0] != 'P' || in[1] != 'T' || in[2] != 'K' || in[3] != '1') return false;
    if (get_le16(in + 4) != TANK_SNAPSHOT_VERSION) return false;

    uint16_t raw_size = get_le16(in + 6);
    if (raw_size != sizeof(tank_t)) return false;             /* layout mismatch: refuse */
    uint32_t want_hash = get_le32(in + 8);

    mz_ulong dest_len = (mz_ulong)sizeof(tank_t);
    int rc = mz_uncompress((uint8_t *)out, &dest_len,
                           in + TANK_SNAPSHOT_HEAD, (mz_ulong)(n - TANK_SNAPSHOT_HEAD));
    if (rc != MZ_OK || dest_len != sizeof(tank_t)) return false;

    if (fnv1a((const uint8_t *)out, (size_t)dest_len) != want_hash) return false;
    return true;
}
