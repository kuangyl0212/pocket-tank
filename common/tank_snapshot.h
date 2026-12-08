/* tank_snapshot.h — byte-exact tank_t snapshot codec for the companion BLE link.
 *
 * What crosses BLE is the tank STATE, never pixels: the board's 240x240 screen
 * stays a pure tank, the Android app renders the same 448x448 world itself.
 * This codec serializes a whole tank_t as one compressed frame; the app's
 * decoder (Task 4) unpacks the same layout. This header pins that contract.
 *
 * Frame (little-endian everywhere; the phone is little-endian, the bytes are
 * explicit so the host's endianness is never relied on):
 *
 *   offset  size  field
 *   0       4     magic "PTK1"
 *   4       2     u16  version (TANK_SNAPSHOT_VERSION)
 *   6       2     u16  raw_size = sizeof(tank_t)
 *   8       4     u32  fnv1a hash over the raw tank_t bytes
 *   12      ...   zlib stream (RFC 1950, windowBits 15, level 6; a plain zlib
 *                 stream, NOT gzip - java.util.zip.Inflater reads it directly)
 *
 * On the wire a frame is split into TANK_CHUNK_PAYLOAD_MAX-byte payload chunks:
 *   0x54 0x4B | id u16 LE | seq u16 LE | total u16 LE | payload...
 * Ruling R2: with one board tank the chunk `id` field is fixed to 0. The
 * receiver reassembles on seq/total and accepts a frame only when every seq
 * 0..total-1 arrived. The last chunk's payload may be shorter than 240 bytes;
 * every other chunk carries a full 240-byte payload.
 */
#ifndef TANK_SNAPSHOT_H
#define TANK_SNAPSHOT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tank.h"

#define TANK_SNAPSHOT_VERSION    1u
#define TANK_SNAPSHOT_HEAD       12    /* magic4 + version2 + raw_size2 + hash4 */

#define TANK_CHUNK_MAGIC0        0x54u
#define TANK_CHUNK_MAGIC1        0x4Bu
#define TANK_CHUNK_HEAD          8     /* magic2 + id2 + seq2 + total2 */
#define TANK_CHUNK_PAYLOAD_MAX   240
#define TANK_CHUNK_ID_BOARD      0u    /* R2: the single board tank's chunk id */

/* Conservative upper bound for the one-shot zlib stream the encoder produces,
 * mirrored from the vendored miniz 3.1.2 mz_compressBound / mz_deflateBound
 * (common/miniz/miniz.c:324). Kept as one shared expression here so the
 * encoder's capacity guard and the firmware's static frame buffer size from
 * the same formula and cannot drift apart. */
#define TANK_SNAPSHOT_ZLIB_BOUND(raw)                                   \
    ( ((raw) * 110u / 100u + 128u)                                      \
      > ((raw) + (((raw) / (31u * 1024u)) + 1u) * 5u + 128u)           \
      ? ((raw) * 110u / 100u + 128u)                                   \
      : ((raw) + (((raw) / (31u * 1024u)) + 1u) * 5u + 128u) )

/* Worst-case encoded frame: PTK1 header + zlib bound for one sizeof(tank_t). */
#define TANK_SNAPSHOT_FRAME_CAP \
    (TANK_SNAPSHOT_HEAD + TANK_SNAPSHOT_ZLIB_BOUND(sizeof(tank_t)))

/* Encode `t` into `out`. Returns the frame's byte count, or 0 on overflow
 * (cap too small) or compression failure. The raw tank_t is hashed before it
 * is compressed; the hash travels in the header, the payload is the zlib
 * stream. */
size_t tank_snapshot_encode(const tank_t *t, uint8_t *out, size_t cap);

/* Verify magic/version/raw_size/hash, inflate the payload, and write the raw
 * tank_t into `out`. Returns false on any mismatch, a truncated stream, or a
 * hash that does not match the inflated bytes. */
bool tank_snapshot_decode(const uint8_t *in, size_t n, tank_t *out);

#endif
