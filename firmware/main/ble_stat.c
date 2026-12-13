/* ble_stat.c — the 1 Hz stat JSON (Task A4; shape pinned by the plan and the host test). */
#include "ble_stat.h"

#include <stdio.h>

void ble_stat_json(char *out, int cap, int f, float hu, int pe, int rd, int ni, int al, int sd, int tr, float fps, int br, int vo) {
    snprintf(out, (size_t)cap,
             "{\"f\":%d,\"hu\":%.1f,\"pe\":%d,\"rd\":%d,\"ni\":%d,\"al\":%d,\"sd\":%d,\"tr\":%d,\"fps\":%.1f,\"br\":%d,\"vo\":%d}",
             f, hu, pe, rd, ni, al, sd, tr, fps, br, vo);
}
