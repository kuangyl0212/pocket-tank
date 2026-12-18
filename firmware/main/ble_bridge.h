/* ble_bridge.h — the companion app's BLE console bridge (Task A5).
 * Nordic-UART-style: `cmd` (write) lines go to director_command on the tank
 * task; replies (ESP_LOG lines tagged director / pocket-tank) notify back on
 * `out`; a 1 Hz stat JSON notifies on `stat`. Wi-Fi stays off (NO_RADIO). */
#pragma once
#include "tank.h"

void ble_bridge_start(void);        /* NimBLE up + advertising board_identity.h's name; installs the log tee */
void ble_bridge_poll(tank_t *t);    /* once per frame, tank task: BLE lines -> director_command, replies -> notify, 1 Hz stat */
void ble_bridge_event_sd(int n);   /* EVT: sand-dollar award line; no-op when unsubscribed or disconnected */
void ble_bridge_event_sound(int cue, int pitch_q8, bool start);  /* EVT: cue mirror snd line; no-op when unsubscribed / disconnected / deferred */
