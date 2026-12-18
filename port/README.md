# pocket-tank on the ESP32-S3 SuperMini + 1.54" ST7789 (240×240)

A model-free port: the tank is the upstream `common/` code, untouched, driven by
`advisor.c`'s **rules** advisor instead of the 7.56 MB model (which does not fit
4 MB flash). Same renderer, same art, same progression — the "plain
electronic fish tank" first; the model later (see the port plan).

## Wiring (as the SuperMini doc)

| Signal | GPIO | Note |
| --- | --- | --- |
| SCLK | 12 | |
| MOSI | 11 | |
| RST | 8 | |
| DC | 9 | |
| CS | 10 | |
| BL | 3V3 | always on (`SM_PIN_LCD_BL` is -1) |
| — | | |
| touch SDA (optional) | 5 | CST816 / FT6236, I²C |
| touch SCL (optional) | 6 | |
| touch RST (optional) | 7 | |

No touch wired yet: `touch_port_stub.c` is used, so the tank swims and the
rules advisor keeps the fish fed by their own `seek_food` behaviour, but there
is no tap-to-feed. Adding a CST816 is the next step, not this one.

## Build

ESP-IDF **v5.4.1** (not Arduino). The default build carries the Wi-Fi station
overlay (`sdkconfig.supermini-wifi`); `PT_SM_WIFI=0` builds the no-radio stub:

```
cd firmware
idf.py set-target esp32s3
idf.py -B build-smwifi build                 # default: Wi-Fi station + TCP remote
PT_SM_WIFI=0 idf.py -B build-smstub build   # no-radio stub (bench/regression)
idf.py -B build-smwifi -p COMx flash monitor
```

The console is the native USB (no UART chip): `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y`.
If nothing prints, the wrong console is selected — the same trap as the
SuperMini's Arduino builds.

Partition table: `partitions_supermini.csv` — 4 MB, `factory` 1.75 MB,
`storage` 2.13 MB, **no model, no OTA slot**.

## What the port does

- `display_port_st7789_supermini.c` — SPI2 at 80 MHz, 24-row DMA stripes,
  `esp_lcd_panel_st7789`. Fits the 448×368 frame to 240×197 at y 21, black
  bars above and below (`pt_screen.c`), 2×2 box downsample + byte swap.
- `pt_screen.c` — pure integer geometry, host-tested (`port/host/test_pt_screen.c`):
  spans partition the world exactly (no gaps, no doubled lines), letterbox
  rejection, box-filter maths, wire order, touch inverse.
- `psram_plan.h` — KV and prefill buffers drop to 0 on this board (no model),
  headroom 256 KB, so the 2 MB PSRAM is enough.
- `board_pins.h` — the `SM_*` block.
- `sdkconfig.supermini` — 4 MB QIO flash, QUAD PSRAM (the FH4R2 is not octal),
  USB console, no signing, no OTA; the base keeps the radio stubbed, and
  `sdkconfig.supermini-wifi` (the default layer) compiles the S3 station.

## Panel tuning (first boot)

1. **Offset**: `SM_PANEL_GAP_Y` 0 is right for most 240×240 modules; if the
   image is shifted, try 80 (a 240×320 RAM panel addressed as 240×240).
2. **Colour**: `esp_lcd_panel_invert_color(true)` is the default here; if the
   tank looks like a photo negative, flip it.
3. **Rotation**: the panel is square, so no rotation is needed; `MADCTL` is
   exposed (`display_port_set_madctl`) if the module is mounted on its side.
4. **Tearing**: 80 MHz is the ceiling on a short dupont run; drop
   `SM_PANEL_PCLK_HZ` to 40 MHz if you see sparkle.

## Verification so far

| Step | State |
| --- | --- |
| Geometry / box filter / wire order (host) | **green**, `make -C port/host test` |
| Frame rendering (host, real `render.c`) | **green**, `port/host/preview 150 out` → `world.ppm`, `panel.ppm` |
| Firmware compiles (ESP-IDF 5.4.1) | see the build log |
| On the glass (flash + photo) | not yet — needs the board |
