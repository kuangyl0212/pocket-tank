/* display_port_st7789_supermini.c — the pocket-tank frame on an ESP32-S3
 * SuperMini's 1.54" 240x240 ST7789, over plain SPI.
 *
 * The tank renders its native world (common/render.c is untouched). The
 * companion build (TANK_240SQ) runs the straight 448x448 square world, fitted
 * at one scale both axes: the view fills the 240x240 panel, no bars. The
 * landscape fallback (448x368) fits to full width, centred, 240x197 at y 21
 * with black bars. The geometry lives in pt_screen.c, host-tested.
 * Every frame is box-downsampled into 24-row stripes and sent by the SPI
 * DMA; the panel is square, so no rotation is needed (MADCTL is exposed).
 *
 * Wiring (see board_pins.h, SM_*):
 *   SCLK 12  MOSI 11  RST 8  DC 9  CS 10  BL -> 3V3 (always on)
 */
#include <string.h>
#ifndef PT_AB_TEST
#define PT_AB_TEST 0        /* 1: left half byte-swapped, right half raw - a colour A/B on the glass */
#ifndef PT_FILL_TEST
#define PT_FILL_TEST 0      /* 1: four known blocks through the flush path (red / green / blue / teal) */
#endif
#endif
#include "display_port.h"
#include "board_pins.h"
#include "pt_screen.h"
#include "tank.h"
#include "backgrounds.h"
#include "boot_show.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "driver/spi_master.h"
#include "driver/i2c_master.h"
#include "esp_heap_caps.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "display";

#define STRIPE_ROWS 24
#define STRIPE_PX   (PT_PANEL_W * STRIPE_ROWS)

static esp_lcd_panel_io_handle_t s_io;
static esp_lcd_panel_handle_t    s_panel;
static i2c_master_bus_handle_t   s_i2c;
static SemaphoreHandle_t         s_done;
static uint16_t                 *s_stripe[2];
static int                       s_cur;
static bool                      s_on;
static uint8_t                   s_brightness = 255;
static uint8_t                   s_madctl = 0x00;      /* no mirror, no swap: the panel upright */
static int                       s_gap_x, s_gap_y;
static int64_t                   s_wait_us, s_send_us;

static bool IRAM_ATTR on_color_done(esp_lcd_panel_io_handle_t io,
                                    esp_lcd_panel_io_event_data_t *ed,
                                    void *ctx) {
    (void)io; (void)ed; (void)ctx;
    BaseType_t hp = pdFALSE;
    xSemaphoreGiveFromISR(s_done, &hp);
    return hp == pdTRUE;
}

/* the panel's own power/init sequence, shared by boot and wake */
static void panel_sequence(void) {
    esp_lcd_panel_reset(s_panel);
    esp_lcd_panel_init(s_panel);
    /* COLMOD: 16-bit/px, whatever the driver left it at — an 18-bit panel
       reads our two bytes per pixel as one and a half, and the hues slide */
    { uint8_t colmod = 0x55; esp_lcd_panel_io_tx_param(s_io, 0x3A, &colmod, 1); }
    esp_lcd_panel_set_gap(s_panel, s_gap_x, s_gap_y);
    esp_lcd_panel_invert_color(s_panel, true);       /* the 1.54" IPS panels are inverted */
    esp_lcd_panel_io_tx_param(s_io, 0x36, &s_madctl, 1);
    if (s_brightness != 255) esp_lcd_panel_io_tx_param(s_io, 0x51, &s_brightness, 1);
    esp_lcd_panel_disp_on_off(s_panel, true);
    s_on = true;
}

/* DIAGNOSTIC ONLY: six bars - red, green, blue, white, gray, black - held for
   20 s at boot, so one photo tells us the wiring's real colour mapping */
static int64_t s_pat_until;
static void s_test_pattern(void) {
    static const uint16_t bars[6] = {0xF800, 0x07E0, 0x001F, 0xFFFF, 0x8410, 0x0000};
    uint16_t line[PT_PANEL_W];
    for (int x = 0; x < PT_PANEL_W; x++) {
        uint16_t v = bars[x / (PT_PANEL_W / 6)];
        line[x] = (uint16_t)((v >> 8) | (v << 8));   /* what the wire wants: high byte first */
    }
    for (int y = 0; y < PT_PANEL_H; y++)
        esp_lcd_panel_draw_bitmap(s_panel, 0, y, PT_PANEL_W, y + 1, line);
}

bool display_port_init(void) {
    s_gap_x = SM_PANEL_GAP_X;
    s_gap_y = SM_PANEL_GAP_Y;

    spi_bus_config_t bus = {
        .mosi_io_num = SM_PIN_LCD_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = SM_PIN_LCD_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = STRIPE_PX * 2,
    };
    if (spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO) != ESP_OK) {
        ESP_LOGE(TAG, "SPI2 bus init failed");
        return false;
    }

    /* the I2C bus the tank expects on every board: nothing answers on this
       one (no PMIC, no touch, no RTC chip), and every probe says so */
    i2c_master_bus_config_t icfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = SM_PIN_I2C_SDA,
        .scl_io_num = SM_PIN_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    if (i2c_new_master_bus(&icfg, &s_i2c) != ESP_OK) {
        ESP_LOGW(TAG, "no I2C bus: no touch, no PMIC on this board");
        s_i2c = NULL;
    }

    esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num = SM_PIN_LCD_CS,
        .dc_gpio_num = SM_PIN_LCD_DC,
        .spi_mode = 0,
        .pclk_hz = SM_PANEL_PCLK_HZ,
        .trans_queue_depth = 4,
        .on_color_trans_done = on_color_done,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    if (esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST,
                                 &io_cfg, &s_io) != ESP_OK) {
        ESP_LOGE(TAG, "panel io init failed");
        return false;
    }

    esp_lcd_panel_dev_config_t dev = {
        .reset_gpio_num = SM_PIN_LCD_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    if (esp_lcd_new_panel_st7789(s_io, &dev, &s_panel) != ESP_OK) {
        ESP_LOGE(TAG, "ST7789 panel init failed");
        return false;
    }
    panel_sequence();

    if (!s_done) s_done = xSemaphoreCreateBinary();
    for (int i = 0; i < 2; i++)
        if (!s_stripe[i]) s_stripe[i] = heap_caps_malloc(STRIPE_PX * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!s_stripe[0] || !s_stripe[1]) { ESP_LOGE(TAG, "no DMA stripe RAM"); return false; }

    ESP_LOGI(TAG, "ST7789 240x240 on SPI: view %dx%d at y %d, %d MHz",
             pt_view_rect().w, pt_view_rect().h, pt_view_rect().y,
             (int)(SM_PANEL_PCLK_HZ / 1000000));
    return true;
}

void display_port_flush(const uint16_t *fb) {
    if (!s_panel || !fb) return;
    if (s_pat_until && esp_timer_get_time() < s_pat_until) return;   /* DIAGNOSTIC: the bars own the panel */
    { static unsigned n; n++;
      if (n % 200 == 0) {
          int x0, x1, y0, y1;
          pt_view_span_x(120, &x0, &x1); pt_view_span_y(98, &y0, &y1);
          const uint16_t *r0 = fb + y0 * TANK_W + x0;
          const uint16_t *r1 = fb + y1 * TANK_W + x0;
          const char *ramp = " .:-=+*#%@";
          char line[64]; int c = 0;
          ESP_LOGE(TAG, "PATCH y%d: %04x %04x %04x %04x %04x %04x | y%d: %04x %04x %04x %04x %04x %04x",
                   y0, r0[0], r0[1], r0[2], r0[3], r0[4], r0[5],
                   y1, r1[0], r1[1], r1[2], r1[3], r1[4], r1[5]);
          for (int rx = 0; rx < 48; rx++) {
              uint16_t v = pt_sample(fb, TANK_W, rx * 5, 98);
              int r = ((v >> 11) & 31) * 255 / 31;
              int g = ((v >> 5) & 63) * 255 / 63;
              int b = (v & 31) * 255 / 31;
              int lum = (r * 30 + g * 59 + b * 11) / 100;
              line[c++] = ramp[lum * 9 / 255];
          }
          line[c] = 0; ESP_LOGE(TAG, "ROW98|%s|", line);
      } }
    for (int y = 0; y < PT_PANEL_H; y += STRIPE_ROWS) {
        int rows = PT_PANEL_H - y;
        if (rows > STRIPE_ROWS) rows = STRIPE_ROWS;
        uint16_t *out = s_stripe[s_cur];
        for (int j = 0; j < rows; j++) {
            int py = y + j;
            uint16_t *row = out + j * PT_PANEL_W;
            if (py < pt_view_rect().y || py >= pt_view_rect().y + pt_view_rect().h) {
                memset(row, 0, PT_PANEL_W * 2);           /* the letterbox */
                continue;
            }
            for (int px = 0; px < PT_PANEL_W; px++) {
                uint16_t s = pt_sample(fb, TANK_W, px, py);
#if PT_FILL_TEST            /* four known blocks through the REAL flush path */
                uint16_t q = (py < PT_PANEL_H / 2) ? (px < PT_PANEL_W / 2 ? 0xF800 : 0x07E0)
                                                   : (px < PT_PANEL_W / 2 ? 0x001F : 0x0947);
                s = q;
#endif
#if PT_AB_TEST             /* left half: bytes swapped as now; right half: raw, no swap */
                row[px] = (px < PT_PANEL_W / 2) ? pt_wire(s) : s;
#else
                row[px] = pt_wire(s);
#endif
            }
        }
        int64_t t0 = esp_timer_get_time();
        xSemaphoreTake(s_done, 0);                        /* drop a stale completion */
        esp_lcd_panel_draw_bitmap(s_panel, 0, y + s_gap_y, PT_PANEL_W, y + rows + s_gap_y, out);
        if (xSemaphoreTake(s_done, pdMS_TO_TICKS(100)) == pdTRUE) {
            int64_t t1 = esp_timer_get_time();
            s_wait_us += t1 - t0;
            s_send_us += t1 - t0;
        } else {
            ESP_LOGW(TAG, "stripe %d timed out", y);
        }
        s_cur ^= 1;
    }
}

void display_port_flush_prof(int64_t *wait_us, int64_t *send_us) {
    if (wait_us) *wait_us = s_wait_us;
    if (send_us) *send_us = s_send_us;
    s_wait_us = s_send_us = 0;
}

/* the pipeline is not built for this port: main falls back to the plain flush */
bool display_port_flush_async(const uint16_t *fb, void (*done)(const uint16_t *, void *), void *arg) {
    (void)fb; (void)done; (void)arg;
    return false;
}
void display_port_flush_wait(const uint16_t *fb) { (void)fb; }
void display_port_flush_async_prof(int64_t *task_us, int *frames, int64_t *copy_us) {
    if (task_us) *task_us = 0;
    if (frames) *frames = 0;
    if (copy_us) *copy_us = 0;
}

void display_port_sleep(void) {
    if (!s_panel) return;
    esp_lcd_panel_disp_on_off(s_panel, false);
    esp_lcd_panel_io_tx_param(s_io, 0x10, NULL, 0);       /* sleep in */
    s_on = false;
}

void display_port_wake(void) {
    if (!s_panel || s_on) return;
    esp_lcd_panel_io_tx_param(s_io, 0x11, NULL, 0);       /* sleep out */
    vTaskDelay(pdMS_TO_TICKS(120));
    panel_sequence();
}

void display_port_set_brightness(uint8_t level) {
    s_brightness = level;
    if (s_io && s_panel) esp_lcd_panel_io_tx_param(s_io, 0x51, &s_brightness, 1);
}
uint8_t display_port_brightness(void) { return s_brightness; }

void display_port_set_inverted(bool inverted) {
    esp_lcd_panel_mirror(s_panel, inverted, inverted);
}
void display_port_set_quarter(int q) { (void)q; }
bool display_port_quarters(void) { return false; }

void display_port_side_tune(int madctl, int gx, int gy) {
    if (madctl >= 0) s_madctl = (uint8_t)madctl;
    if (gx >= 0) s_gap_x = gx;
    if (gy >= 0) s_gap_y = gy;
    if (!s_panel) return;
    esp_lcd_panel_set_gap(s_panel, s_gap_x, s_gap_y);
    esp_lcd_panel_io_tx_param(s_io, 0x36, &s_madctl, 1);
}
void display_port_side_info(int *madctl, int *gx, int *gy, bool *on) {
    if (madctl) *madctl = s_madctl;
    if (gx) *gx = s_gap_x;
    if (gy) *gy = s_gap_y;
    if (on) *on = s_on;
}
void display_port_probe(bool on) { (void)on; }

/* ---- the rest of the board's answers: this board is a bare S3 ---- */
bool display_port_panel_power_check(void) { return false; }
uint32_t display_port_panel_heals(void) { return 0; }
int  display_port_boot_reg90(void) { return -1; }
bool display_port_panel_up(void) { return s_on; }
bool display_port_board_back(void) { return false; }
void display_port_panel_rail_test_off(void) {}
void display_port_deep_sleep_pins(bool tp_awake_high) { (void)tp_awake_high; }
void display_port_deep_sleep_bus(void) {}
void display_port_deep_standby(void) {}

bool board_is_round(void) { return false; }
i2c_master_bus_handle_t board_i2c_bus(void) { return s_i2c; }
/* no board chip to ask (the stub's answer): a NULL here means "unknown",
   which is also what keeps main from raising the WRONG VERSION card for
   a build whose PT_BOARD is another board's name */
const char *board_port_hw(void) { return NULL; }
bool board_is_175(void) { return false; }
bool board_is_watch(void) { return false; }
bool board_is_square(void) { return false; }
bool board_has_expander(void) { return false; }
uint8_t board_es7210_addr(void) { return 0; }
void board_sd_select(bool on) { (void)on; }
bool board_port_probed(void) { return true; }
int  board_pwr_sense_pin(void) { return -1; }
void display_port_set_madctl(uint8_t v) { s_madctl = v; if (s_panel) esp_lcd_panel_io_tx_param(s_io, 0x36, &s_madctl, 1); }
uint8_t display_port_madctl(void) { return s_madctl; }

void display_port_frame_origin(int *px, int *py) { if (px) *px = 0; if (py) *py = 0; }
void display_port_set_view(int view) { (void)view; }
int  display_port_view(void) { return DISPLAY_VIEW_FIT; }
void display_port_panel_to_tank(int px, int py, float *tx, float *ty) {
    int wx, wy;
    if (!pt_panel_to_world(px, py, &wx, &wy)) {          /* a bar: the nearest edge of the view */
        if (py < pt_view_rect().y) py = pt_view_rect().y;
        else py = pt_view_rect().y + pt_view_rect().h - 1;
        pt_panel_to_world(px, py, &wx, &wy);
    }
    if (tx) *tx = (float)wx;
    if (ty) *ty = (float)wy;
}
