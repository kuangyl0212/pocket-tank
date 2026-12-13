/* Host preview: renders the real tank (common/render.c) into an RGB565
 * frame, writes the world (TANK_W x TANK_H; 448x368 landscape or 448x448
 * square with -DTANK_240SQ) and the 240x240 fitted panel view as PPM.
 *   ./preview_240 [ticks] [outdir]
 * No SDL, no model: the rules advisor drives the fish, as on a board with
 * no model partition.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tank.h"
#include "render.h"
#include "advisor.h"
#include "pt_screen.h"

static void write_ppm(const char *path, const uint16_t *fb, int w, int h, int stride) {
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); return; }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            uint16_t p = fb[y * stride + x];
            unsigned char rgb[3] = {
                (unsigned char)(((p >> 11) & 31) * 255 / 31),
                (unsigned char)(((p >> 5) & 63) * 255 / 63),
                (unsigned char)((p & 31) * 255 / 31)
            };
            fwrite(rgb, 1, 3, f);
        }
    }
    fclose(f);
}

int main(int argc, char **argv) {
    int ticks = argc > 1 ? atoi(argv[1]) : 90;
    const char *out = argc > 2 ? argv[2] : ".";

    tank_t *t = (tank_t *)calloc(1, sizeof(tank_t));
    uint16_t *fb = (uint16_t *)malloc((size_t)TANK_W * TANK_H * 2);
    uint16_t *panel = (uint16_t *)calloc((size_t)PT_PANEL_W * PT_PANEL_H, 2);
    if (!t || !fb || !panel) { fprintf(stderr, "out of memory\n"); return 1; }

    tank_init(t, 20261207u);
    tank_new_population(t);
    for (int i = 0; i < ticks; i++) tank_tick(t, 1.0f / 30.0f, advisor_rules);

    render_tank(t, fb, TANK_W);

    char path[512];
    snprintf(path, sizeof path, "%s/world.ppm", out);
    write_ppm(path, fb, TANK_W, TANK_H, TANK_W);

    /* the fitted panel: letterbox bars black, the view a box downsample */
    for (int py = 0; py < PT_PANEL_H; py++) {
        for (int px = 0; px < PT_PANEL_W; px++) {
            int wx, wy;
            if (pt_panel_to_world(px, py, &wx, &wy))
                panel[py * PT_PANEL_W + px] = pt_sample(fb, TANK_W, px, py);   /* native for the PPM; pt_wire at the wire */
            else
                panel[py * PT_PANEL_W + px] = 0;
        }
    }
    snprintf(path, sizeof path, "%s/panel.ppm", out);
    write_ppm(path, panel, PT_PANEL_W, PT_PANEL_H, PT_PANEL_W);

    printf("rendered %d ticks: fish %d, world %dx%d -> panel %dx%d (view %dx%d at y %d)\n",
           ticks, t->n_fish, TANK_W, TANK_H, PT_PANEL_W, PT_PANEL_H,
           pt_view_rect().w, pt_view_rect().h, pt_view_rect().y);
    return 0;
}

