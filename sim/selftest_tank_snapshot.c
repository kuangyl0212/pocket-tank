/* selftest_tank_snapshot.c — host test for the tank_t snapshot codec (Task 3).
 *
 * Deterministic fixture: encode -> decode, assert memcmp byte-exact; reject a
 * corrupted payload byte, a truncated buffer, and an undersized cap. Also pins
 * the fixture's compressed size (<= 4096 B) and prints the frame's packet count
 * (240 B payload chunks) — the number that decides whether 15 Hz over BLE fits.
 *
 * Build (plain gcc, no SDL; TANK_240SQ is the 448x448 square world the v3
 * board and App both run, so the gate exercises the 7600-byte layout):
 *   cc -O1 -std=c11 -DTANK_240SQ=1 -Wall -Wextra -Wno-unused-parameter \
 *      -I../common -I../common/miniz \
 *      -o tank_snapshot_host selftest_tank_snapshot.c \
 *      ../common/tank_snapshot.c ../common/miniz/miniz.c \
 *      ../common/miniz/miniz_tdef.c ../common/miniz/miniz_tinfl.c -lm
 * and run ./tank_snapshot_host.
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "tank_snapshot.h"

static int fails;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n", (msg)); fails++; } } while (0)

/* A deterministic, low-entropy tank: mostly small repeating values like a real
 * rested tank's saved state, with a few named scalars set so the header's
 * raw_size / hash have something to pin. */
static void fixture(tank_t *t) {
    memset(t, 0, sizeof *t);
    uint8_t *b = (uint8_t *)t;
    for (size_t i = 0; i < sizeof *t; i++)
        b[i] = (uint8_t)((i * 13u + 7u) & 0x0Fu);          /* 0..15, repeats every 16 B */
    t->n_fish = 2;
    t->clock = 1234.5678;
    t->rng = 0x9E3779B9u;
    t->uid = 0x12345678u;
    t->bg_now = 5;
    t->light_manual_off = false;
    t->trickle_off = false;
    t->sd_balance = 420;
}

int main(void) {
    tank_t src, dst;
    uint8_t buf[16384];

    fixture(&src);

    /* ---- round trip: byte exact, under the 4 KB budget ---- */
    size_t n = tank_snapshot_encode(&src, buf, sizeof buf);
    CHECK(n != 0, "encode returns the frame byte count (0 on failure)");
    if (n) {
        CHECK(n <= 4096, "fixture snapshot compresses to <= 4096 bytes");
        CHECK(buf[0] == 'P' && buf[1] == 'T' && buf[2] == 'K' && buf[3] == '1',
              "magic PTK1 at offset 0");
        uint16_t ver = (uint16_t)(buf[4] | buf[5] << 8);
        uint16_t raw = (uint16_t)(buf[6] | buf[7] << 8);
        CHECK(ver == TANK_SNAPSHOT_VERSION, "version u16 LE at offset 4");
        CHECK(raw == sizeof(tank_t), "raw_size u16 LE at offset 6 == sizeof(tank_t)");

        memset(&dst, 0xA5, sizeof dst);
        CHECK(tank_snapshot_decode(buf, n, &dst), "decode accepts the valid frame");
        CHECK(memcmp(&src, &dst, sizeof src) == 0, "round-trip is byte-exact");

        int chunks = (int)((n + TANK_CHUNK_PAYLOAD_MAX - 1) / TANK_CHUNK_PAYLOAD_MAX);
        printf("fixture: raw=%zu encoded=%zu chunks=%d frame_cap=%zu (payload <= %d B)\n",
               sizeof src, n, chunks, (size_t)TANK_SNAPSHOT_FRAME_CAP, TANK_CHUNK_PAYLOAD_MAX);
    }

    /* ---- regression: the firmware's static frame buffer is sized from the
     * same shared zlib bound the encoder guards against. Encode into a buffer
     * of exactly that size (not the 16 KB scratch) and require success; the
     * old tighter zlib formula would have returned 0 here. ---- */
    uint8_t exact[TANK_SNAPSHOT_FRAME_CAP];
    size_t n_exact = tank_snapshot_encode(&src, exact, sizeof exact);
    CHECK(n_exact != 0, "encode succeeds into the firmware-sized frame buffer");

    /* ---- corrupted payload byte: rejected (zlib check + fnv1a both guard it) ---- */
    if (n) {
        uint8_t bad[16384];
        memcpy(bad, buf, n);
        bad[TANK_SNAPSHOT_HEAD + 3] ^= 0xFF;
        CHECK(!tank_snapshot_decode(bad, n, &dst), "corrupted payload byte rejected");

        /* truncated: one byte short */
        CHECK(!tank_snapshot_decode(buf, n - 1, &dst), "truncated buffer rejected");

        /* bad magic */
        uint8_t magic[16384];
        memcpy(magic, buf, n);
        magic[0] = 'X';
        CHECK(!tank_snapshot_decode(magic, n, &dst), "bad magic rejected");
    }

    /* ---- overflow: cap too small returns 0, no partial write counted ---- */
    uint8_t tiny[32];
    CHECK(tank_snapshot_encode(&src, tiny, sizeof tiny) == 0, "undersized cap returns 0");

    if (fails) { printf("tank_snapshot FAIL (%d)\n", fails); return 1; }
    printf("tank_snapshot PASS\n");
    return 0;
}
