# PocketReef Wi-Fi RAM 门 — Task 13a

The on-demand station build (`CONFIG_POCKET_TANK_WIFI`) must leave enough
internal SRAM for the later board LLM stacks (Task 14). This document records
the gate, the build-time figures we can measure today, and the heap numbers
that still have to be taken on the board after a real join.

## The gate

After a successful join, `wifi_console_poll` drains the job, reads the free
heap through the net port, and emits two report lines on the NUS console:

```
RAM|internal|<bytes>
RAM|psram|<bytes>
```

`wifi_console_ram_ok()` is held true only when **internal free ≥ 20 KB**
(`RAM_GATE_INTERNAL_MIN` in `common/wifi_console.c`). That flag is the later
Task 14 precondition for enabling on-board inference; it is not a substitute
for a measured headroom number.

| Source | Internal free | PSRAM free |
|---|---|---|
| `net_port_stub.c` (shipping no-radio build) | `-1` (no `RAM|` line emitted) | `-1` |
| `sim/net_port_sim.c` (host gate) | `64 * 1024` (64 KB) | `1024 * 1024` (1 MB) |
| `firmware/main/net_port_esp.c` | `heap_caps_get_free_size(MALLOC_CAP_INTERNAL)` | `heap_caps_get_free_size(MALLOC_CAP_SPIRAM)` |

`-1` is the "seam has no radio" sentinel: the console skips the heap line
rather than report a bogus zero.

## Build-time flash figures (measured in WSL / IDF v5.4.1)

App partition `0x2b0000` (2.75 MB). No board was flashed for Task 13a; these
are link-time binary sizes only.

| Build | Config | App binary | App partition free |
|---|---|---|---|
| OFF (shipping default) | `CONFIG_POCKET_TANK_NO_RADIO=y`, stub port, BLE on | `0x1c9a90` | `0xe6570` (33%) |
| ON (opt-in station) | `CONFIG_POCKET_TANK_WIFI=y`, esp station port, link stub, BLE on | `0x23c410` | `0x73bf0` (17%) |

The ON image carries the Wi-Fi station stack, LwIP and the concurrent BLE
coexistence layer; the ~490 KB increase over OFF is accounted for there.

## Wi-Fi buffer / PSRAM tuning (`firmware/sdkconfig.supermini-wifi`)

The base `sdkconfig.defaults` sizes the radio for the OTA trickle
(static RX 6, dynamic RX 12, dynamic TX 12, RX BA window 6). The station
companion overlay keeps it lean:

| Key | Base defaults | ON overlay | Note |
|---|---|---|---|
| `ESP_WIFI_STATIC_RX_BUFFER_NUM` | 6 | 2 | RX BA window must stay ≤ 2 × static RX |
| `ESP_WIFI_DYNAMIC_RX_BUFFER_NUM` | 12 | 8 | |
| `ESP_WIFI_DYNAMIC_TX_BUFFER_NUM` | 12 | 8 | |
| `ESP_WIFI_RX_BA_WIN` | 6 | 4 | 4 ≤ 2 × 2, the IDF config check limit |
| `ESP_COEX_SW_COEXIST_ENABLE` | — | y | BLE + Wi-Fi concurrent on the single radio |

PSRAM settings inherited from `sdkconfig.defaults` (not overridden in the
overlay): `SPIRAM=y` (octal, 80 MHz), `SPIRAM_USE_MALLOC=y`,
`SPIRAM_MALLOC_ALWAYSINTERNAL=8192`, `SPIRAM_MALLOC_RESERVE_INTERNAL=65536`,
`SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y` (the Wi-Fi/LwIP allocations that can live
externally are pushed to PSRAM).

## Heap headroom — NOT measurable without flashing

The free internal/PSRAM figures **after a real join** cannot be recorded from
the host gate or the link: no hardware run is permitted under the Task 13a
constraints. The ON overlay has not been flashed. The following rows are to be
filled in on the SuperMini after a `wifi join` to a real router, with BLE
connected at the same time.

| Metric | Measured | Note |
|---|---|---|
| Internal free before join | _not measured on hardware_ | |
| Internal free after join | _not measured on hardware_ | must clear the 20 KB gate |
| PSRAM free after join | _not measured on hardware_ | |
| Internal free after `wifi off` | _not measured on hardware_ | whether the station teardown returns the heap |
| BLE + Wi-Fi concurrent internal headroom | _not measured on hardware_ | worst case for Task 14 inference |

If the post-join internal free lands under 20 KB on the board, the next levers
are further shrinking the dynamic RX/TX buffers, moving LwIP buffers to PSRAM,
or deferring BLE while the station is joined.

## What the host gate proves vs. not

- **Proved on host:** the gate reads the seam, emits the two `RAM|` lines, and
  sets `wifi_console_ram_ok()` against the 20 KB threshold; the sim port returns
  a fixed 64 KB internal / 1 MB PSRAM that passes the gate.
- **Not proved without hardware:** real AP scan, association/DHCP/IP assignment,
  the internal-vs-PSRAM split under the radio stack, reason mapping against a
  real router, and any headroom under concurrent BLE traffic.
