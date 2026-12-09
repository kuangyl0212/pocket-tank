/* tank_snapshot.h — byte-exact tank_t snapshot codec for the companion BLE link.
 *
 * What crosses BLE is the tank STATE, never pixels: the board's 240x240 screen
 * stays a pure tank, the Android app renders the same 448x448 world itself.
 *
 * V3 (2026-12-09): a zero-run RLE payload over the raw tank_t bytes. The board
 * still allocates nothing and never calls miniz (whose deflate workspace was
 * ~100 KB, larger than the largest free block). The encoding is lossless, so
 * the phone reconstructs the exact tank_t and the real render.c draws the same
 * pixels as the board/host golden. A two-fish tank is ~1.4 KB on the wire.
 *
 * Frame (little-endian everywhere; the phone is little-endian, the bytes are
 * explicit so the host's endianness is never relied on):
 *
 *   offset  size  field
 *   0       4     magic "PTK1"
 *   4       2     u16  version (TANK_SNAPSHOT_VERSION)
 *   6       2     u16  raw_size = sizeof(tank_t)
 *   8       4     u32  fnv1a hash over the RAW tank_t bytes (not the RLE bytes)
 *   12      ...   RLE payload:
 *                  0x00 0x01..0xFE           -> that many zero bytes
 *                  0x00 0xFF u16 LE          -> that many zero bytes (>=255)
 *                  0x01..0xFF                -> one literal byte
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

#define TANK_SNAPSHOT_VERSION    3u
#define TANK_SNAPSHOT_HEAD       12    /* magic4 + version2 + raw_size2 + hash4 */

#define TANK_CHUNK_MAGIC0        0x54u
#define TANK_CHUNK_MAGIC1        0x4Bu
#define TANK_CHUNK_HEAD          8     /* magic2 + id2 + seq2 + total2 */
#define TANK_CHUNK_PAYLOAD_MAX   240
#define TANK_CHUNK_ID_BOARD      0u    /* R2: the single board tank's chunk id */

/* V3 frame: header + zero-run RLE of one raw tank_t. 4 KB is headroom: the
 * deterministic two-fish fixture encodes to ~1.4 KB, and a pathological
 * alternating zero/nonzero pattern still cannot overflow this (the encoder
 * returns 0 rather than write a partial frame). No compressed bound from zlib. */
#define TANK_SNAPSHOT_FRAME_CAP (TANK_SNAPSHOT_HEAD + 4096)

/* Encode `t` into `out`. Returns the frame's byte count, or 0 if `out` is
 * null, smaller than the header, or the RLE payload does not fit `cap`. The
 * raw bytes are hashed with FNV-1a and the hash travels in the header. */
size_t tank_snapshot_encode(const tank_t *t, uint8_t *out, size_t cap);

/* Verify magic/version/raw_size/hash, decode the RLE payload, and copy the
 * exact raw tank_t into `out`. Returns false on any mismatch, truncation,
 * trailing bytes, or hash failure. */
bool tank_snapshot_decode(const uint8_t *in, size_t n, tank_t *out);

#endif
