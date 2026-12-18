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

`wifi_console_ram_ok()` is held true only when **internal free ≥ 24 KB**
(`RAM_GATE_INTERNAL_MIN` in `common/wifi_console.c`). That flag is the later
Task 14 precondition for enabling on-board inference; it is not a substitute
for a measured headroom number, and it is separate from the worker creation
floor (`NET_WORKER_MIN_FREE` in `net_port_esp.c`, 13 KB for the 12 KB net
worker stack).

All three internal-free figures are read the same way:
`net_port_internal_free()` → `heap_caps_get_free_size(MALLOC_CAP_INTERNAL)`.

- **启动后**: read at `app_main` done, after the BLE and Wi-Fi preinit.
- **join 后**: read in `drain_join`, right after `WIFI|connected|<ip>`.
- **断开后**: read after the `WIFI|off` teardown settles.

| Source | Internal free | PSRAM free |
|---|---|---|
| `net_port_stub.c` (PT_SM_WIFI=0 stub build) | `-1` (no `RAM|` line emitted) | `-1` |
| `sim/net_port_sim.c` (host gate) | `64 * 1024` (64 KB) | `1024 * 1024` (1 MB) |
| `firmware/main/net_port_esp.c` | `heap_caps_get_free_size(MALLOC_CAP_INTERNAL)` | `heap_caps_get_free_size(MALLOC_CAP_SPIRAM)` |

`-1` is the "seam has no radio" sentinel: the console skips the heap line
rather than report a bogus zero.

## Build-time flash figures (measured in WSL / IDF v5.4.1)

App partition `0x2b0000` (2.75 MB). No board was flashed for Task 13a; these
are link-time binary sizes only.

| Build | Config | App binary | App partition free |
|---|---|---|---|
| OFF (stub, PT_SM_WIFI=0) | `CONFIG_POCKET_TANK_NO_RADIO=y`, stub port, BLE on | `0x1c9ba0` | `0xe6460` (33%) |
| ON (standard build) | `CONFIG_POCKET_TANK_WIFI=y`, esp station port, link stub, BLE on | `0x23c8b0` | `0x73750` (17%) |

The ON image carries the Wi-Fi station stack, LwIP and the concurrent BLE
coexistence layer; the ~490 KB increase over OFF is accounted for there.

## Wi-Fi buffer / PSRAM tuning (`firmware/sdkconfig.supermini-wifi`)

The base `sdkconfig.defaults` sizes the radio for the OTA trickle
(static RX 6, dynamic RX 12, dynamic TX 12, RX BA window 6). The station
companion overlay keeps it lean:

| Key | Base defaults | ON overlay | Note |
|---|---|---|---|
| `ESP_WIFI_STATIC_RX_BUFFER_NUM` | 6 | 2 | RX BA window must stay ≤ 2 × static RX |
| `ESP_WIFI_DYNAMIC_RX_BUFFER_NUM` | 12 | 4 | |
| `ESP_WIFI_DYNAMIC_TX_BUFFER_NUM` | 12 | 4 | |
| `ESP_WIFI_STATIC_TX_BUFFER_NUM` | 16 | 4 | ~1.6 KB each; trimmed 8→4 on 2026-12-12 |
| `ESP_WIFI_MGMT_SBUF_NUM` | 32 | 16 | management short buffers |
| `ESP_WIFI_RX_BA_WIN` | 6 | 4 | 4 ≤ 2 × 2, the IDF config check limit |
| `LWIP_TCP_SND_BUF_DEFAULT` | 5760 | 5840 | `4 × 1460`; sanity floor `2 × TCP_MSS` (`2 × 1440`); smaller fails the compile-time check |
| `LWIP_TCP_WND_DEFAULT` | 5760 | 5840 | `4 × 1460`; Kconfig floor; receive window must stay ≥ `TCP_MSS` |
| `ESP_COEX_SW_COEXIST_ENABLE` | — | y | BLE + Wi-Fi concurrent on the single radio |

The LwIP window cuts trade throughput for internal RAM; the local companion
link is v1-acceptable. The 4108 B BLE/TCP snapshot frame slots also live in
PSRAM (internal fallback) after the 2026-12-12 trim, so they do not sit in
internal BSS.

PSRAM settings inherited from `sdkconfig.defaults` (not overridden in the
overlay): `SPIRAM=y` (octal, 80 MHz), `SPIRAM_USE_MALLOC=y`,
`SPIRAM_MALLOC_ALWAYSINTERNAL=8192`, `SPIRAM_MALLOC_RESERVE_INTERNAL=65536`,
`SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y` (the Wi-Fi/LwIP allocations that can live
externally are pushed to PSRAM).

## Clock after a join (fix round 1, R23)

The companion build does not run the boot `net_clock_boot` worker (the station
comes up on demand, never at boot). To keep save stamps, fish age and history on
real time, the console makes **exactly one** time-sync attempt after the join
reports `WIFI|connected|<ip>`:

- the seam is split in two so the waiting never touches the tank task:
  `net_port_clock_sync_start()` returns at once and kicks the existing network
  worker; `net_port_clock_sync_take(unix, at_us)` picks up a finished result on a
  later poll. The drain that emits `WIFI|connected` only calls `start()` — the
  App is told connected before any NTP wait, and a failed sync is not an error the
  App sees.
- the worker's NTP look reuses the port's existing client (`ntp_ask`, the same
  helper `net_time_sync` uses) over the live link — no second NTP client, no second
  join, no radio teardown. The three-server fallback is the single-sync list the
  boot sync walks; the console does not loop a failed join.
- a successful result is handed from the console to main.c's
  `device_clock_sync_join`, which stores it in the boot first-sync slots and runs
  the existing `net_clock_rebase` — `settimeofday` + `progression_clock_rebase` +
  RTC/store/NVS the same way a boot first sync lands.
- **One attempt per join, no retry.** If no server answers, or the station is not
  connected, no result is handed over and the clock stays boot-relative until the
  next successful join; that session's stamps, age and history run on boot-relative
  time. The stub build's seam starts nothing and take() returns false.

**Wait times (corrected):** the NTP wait runs on the network worker, never the
tank/director task. Per-ask timeout depends on the radio path: the companion's
plain socket path (`ntp_ask` socket `SO_RCVTIMEO`) is **2 s**; the hosted C6 lwIP
path (`nj` semaphore) is **4 s**. With up to three servers the worker's look can
linger several seconds worst case; that stalls the network worker, not the fish
frame. A slow or silent NTP just fails this join — the next join tries again.

**Busy console:** a `WIFI|fail|timeout` from a second scan/join/**off** while a
job is in flight means "busy, retry later" — it is not a link expiry and does not
mean the station dropped.

**`wifi off` is async (fix round 2):** the console handle returns at once and the
teardown runs as a one-shot job on the network worker (the same start/poll idiom as
the clock sync), so the tank frame never waits on it. `WIFI|off` is emitted only once
the worker has actually torn the driver down; a shutdown that does not settle ends
in one `WIFI|fail|timeout` and the console keeps accepting commands. On the worker,
an in-flight op is given a bounded poll (100 × 50 ms = **5 s**) before the off gives
up; that wait occupies the worker, never the tank task. The synchronous
`net_port_off()` is unchanged for update mode and the boot time check.

Not verified on hardware: a real NTP round-trip over the companion's link, whether
the rebase jump applies cleanly to an already loaded tank, and the RTC store on a
chip-less board.

## Heap headroom — bench measured (79e57b5), post-trim pending

The free internal/PSRAM figures below were read on the SuperMini running the
`79e57b5` wifi image (BLE connected, station joining on demand), before the
2026-12-12 buffer trim. The post-trim rows are to be filled in after reflashing
the perf build and joining a real router with BLE still connected.

| Metric | Measured (79e57b5 bench) | Note |
|---|---|---|
| Internal free before join (`app_main` done) | ~17 KB free, largest block ~10 KB | BLE + Wi-Fi preinit already held |
| Internal free after join | ~16 KB running (`heap int 16 KB`, psram 142 KB) | failed the 24 KB gate; the net worker would not start at 16 KB free |
| PSRAM free after join | ~142 KB | |
| Internal free after `wifi off` | pending reflash | read by the same seam (`net_port_internal_free()`) once the `WIFI|off` teardown settles; whether the station frees the heap |
| BLE + Wi-Fi concurrent internal headroom | ~16 KB under load | worst case for Task 14 inference; target ≥24 KB after trim |
| Internal free after this trim (perf build) | _pending reflash_ | target ≥24 KB internal, 4 KB margin |

The 79e57b5 image joined once at 17 KB free but refused the worker at 16 KB
free (`radio: no room for the net worker (16 KB free)`): the headroom was on
the knife edge, which is why the static TX buffers, LwIP windows and snapshot
frame slots were trimmed. The PT_SM_WIFI=0 stub image sits at ~152 KB internal
free.

## What the host gate proves vs. not

- **Proved on host:** the gate reads the seam, emits the two `RAM|` lines, and
  sets `wifi_console_ram_ok()` against the 24 KB threshold; the sim port returns
  a fixed 64 KB internal / 1 MB PSRAM that passes the gate.
- **Not proved without hardware:** real AP scan, association/DHCP/IP assignment,
  the internal-vs-PSRAM split under the radio stack, reason mapping against a
  real router, and any headroom under concurrent BLE traffic.
