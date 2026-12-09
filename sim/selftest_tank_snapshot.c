/* selftest_tank_snapshot.c — host test for the tank_t snapshot codec (Task 3).
 *
 * Deterministic low-entropy fixture: encode -> decode, assert memcmp byte-exact;
 * reject a corrupted payload byte, a truncated buffer, trailing bytes, and an
 * undersized cap. Pins the encoded size (<= 4096 B) and prints the packet
 * count (240 B payload chunks) — the number that decides whether the snapshot
 * fits NimBLE's mbuf pool.
 *
 * Build (plain gcc, no SDL, no miniz; TANK_240SQ is the 448x448 square world
 * the v3 board and App both run, so the gate exercises the 7600-byte layout):
 *   cc -O1 -std=c11 -DTANK_240SQ=1 -Wall -Wextra -Wno-unused-parameter \
 *      -I../common -o tank_snapshot_host selftest_tank_snapshot.c \
 *      ../common/tank_snapshot.c -lm
 * and run ./tank_snapshot_host.
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "tank_snapshot.h"

static int fails;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n", (msg)); fails++; } } while (0)

/* A deterministic low-entropy tank: zero-filled like a rested two-fish tank,
 * with the named scalars the header's raw_size / hash pin. */
static void fixture(tank_t *t) {
    memset(t, 0, sizeof *t);
    t->n_fish = 2;
    t->clock = 1234.5678;
    t->rng = 0x9E3779B9u;
    t->uid = 0x12345678u;
    t->bg_now = 5;
    t->sd_balance = 420;
    t->fish[0].x = 100.25f;
    t->fish[0].y = 200.5f;
    t->fish[0].size = 1.0f;
    t->fish[0].color = 0x3366CCu;
    t->algae[0] = 7;
    t->algae[300] = 9;
}

int main(void) {
    tank_t src, dst;
    uint8_t buf[16384];

    fixture(&src);

    /* ---- round trip: byte exact, under the 4 KB budget ---- */
    size_t n = tank_snapshot_encode(&src, buf, sizeof buf);
    CHECK(n != 0, "encode returns the frame byte count (0 on failure)");
    if (n) {
        CHECK(n <= 4096, "fixture snapshot encodes to <= 4096 bytes");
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

    /* ---- the firmware's static frame buffer is sized from the same cap ---- */
    uint8_t exact[TANK_SNAPSHOT_FRAME_CAP];
    size_t n_exact = tank_snapshot_encode(&src, exact, sizeof exact);
    CHECK(n_exact != 0, "encode succeeds into the firmware-sized frame buffer");

    /* ---- corrupted payload byte: rejected (the hash guards it) ---- */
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

        /* trailing byte after the last token */
        uint8_t tail[16384];
        memcpy(tail, buf, n);
        tail[n] = 0x42;
        CHECK(!tank_snapshot_decode(tail, n + 1, &dst), "trailing byte rejected");
    }

    /* ---- overflow: cap too small returns 0, no partial write counted ---- */
    uint8_t tiny[32];
    CHECK(tank_snapshot_encode(&src, tiny, sizeof tiny) == 0, "undersized cap returns 0");

    if (fails) { printf("tank_snapshot FAIL (%d)\n", fails); return 1; }
    printf("tank_snapshot PASS\n");
    return 0;
}
