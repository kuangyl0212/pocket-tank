/* ui_port_device.c -- device side of the settings device-setting port
 * (ui_state.h): the gfx quality level and the vignette switch are board
 * settings kept in the NVS "tank" namespace, the same keys the local settings
 * page writes (main.c: SET_TAP_GFX / SET_TAP_VIG). The common ui_state layer
 * never touches NVS itself: every NVS detail stays in this file on the device
 * and in persist_port_sim.c on the host twin.
 */
#include "ui_state.h"
#include "render.h"
#include "nvs_flash.h"
#include <string.h>

/* read a saved byte; a missing key falls back to the board default. */
static int dev_get_u8(const char *key, int dflt) {
    nvs_handle_t h;
    uint8_t v = (uint8_t)dflt;
    if (nvs_open("tank", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, key, &v);
        nvs_close(h);
    }
    return v;
}

int ui_port_device_get(const char *key) {
    if (!key) return -1;
    if (!strcmp(key, "gfx")) return dev_get_u8("gfx", RENDER_GFX_HIGH);
    if (!strcmp(key, "vigoff")) return dev_get_u8("vigoff", 0);
    return -1;
}

int ui_port_device_set(const char *key, int value) {
    if (!key) return -1;

    if (!strcmp(key, "gfx")) {
        if (value < RENDER_GFX_LOW || value > RENDER_GFX_HIGH) return -1;
        if (dev_get_u8("gfx", RENDER_GFX_HIGH) != value) {
            nvs_handle_t h;
            if (nvs_open("tank", NVS_READWRITE, &h) != ESP_OK) return -1;
            nvs_set_u8(h, "gfx", (uint8_t)value);
            nvs_commit(h);
            nvs_close(h);
        }
        render_set_gfx_level(value);
        return 0;
    }

    if (!strcmp(key, "vigoff")) {
        if (value < 0 || value > 1) return -1;
        if (dev_get_u8("vigoff", 0) != value) {
            nvs_handle_t h;
            if (nvs_open("tank", NVS_READWRITE, &h) != ESP_OK) return -1;
            nvs_set_u8(h, "vigoff", (uint8_t)value);
            nvs_commit(h);
            nvs_close(h);
        }
        render_set_vignette(value == 0);
        return 0;
    }

    return -1;
}
