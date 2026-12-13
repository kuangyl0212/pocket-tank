/* ble_tank_frame.c — see ble_tank_frame.h. The single encoder call site for the
 * shared snapshot codec; BLE/TCP both take from this slot. */
#include "ble_tank_frame.h"

#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
static uint8_t *frame_buf_alloc(size_t cap) {
    uint8_t *p = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    if (!p) p = malloc(cap);   /* PSRAM absent: internal fallback, logged by the caller */
    return p;
}
#else
static uint8_t *frame_buf_alloc(size_t cap) { return malloc(cap); }
#endif

bool ble_tank_frame_alloc(ble_tank_frame_t *f) {
    f->data = frame_buf_alloc(TANK_SNAPSHOT_FRAME_CAP);
    f->len = 0;
    f->have = false;
    memset(&f->clk, 0, sizeof f->clk);
    return f->data != NULL;
}

void ble_tank_frame_reset(ble_tank_frame_t *f) {
    f->len = 0;
    f->have = false;
    memset(&f->clk, 0, sizeof f->clk);
}

bool ble_tank_frame_offer(ble_tank_frame_t *f, const tank_t *t) {
    if (!f->data) return false;
    size_t n = tank_snapshot_encode(t, f->data, TANK_SNAPSHOT_FRAME_CAP);
    if (!n) return false;
    f->len = n;
    f->have = true;
    return true;
}

bool ble_tank_frame_take(ble_tank_frame_t *f, uint8_t *out, size_t out_cap, size_t *out_len) {
    if (!f->have || !f->data) return false;
    if (f->len > out_cap) return false;
    if (out) memcpy(out, f->data, f->len);
    if (out_len) *out_len = f->len;
    f->have = false;
    return true;
}

bool ble_tank_frame_due(ble_tank_frame_t *f, uint32_t now_ms, uint32_t period_ms) {
    return ble_tank_sched_due(&f->clk, now_ms, period_ms);
}
