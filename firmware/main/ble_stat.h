/* ble_stat.h — the 1 Hz stat JSON the BLE bridge notifies (Task A4).
 * Pure C formatter, no IDF deps; host-tested by firmware/host_test/ble_stat_host.c.
 * Keys are the Android app's parse contract: f,hu,pe,rd,ni,al,sd,tr,fps,br,vo.
 */
#ifndef BLE_STAT_H
#define BLE_STAT_H

/* out/cap: NUL-terminated JSON, truncated to cap-1. Field order is fixed. */
void ble_stat_json(char *out, int cap, int f, float hu, int pe, int rd, int ni,
                   int al, int sd, int tr, float fps, int br, int vo);

#endif
