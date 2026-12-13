/* net_remote_stub.c — no-Wi-Fi build: the TCP companion transport is absent.
 * Every public entry answers off / no-op so the BLE console, director and
 * bridge link unchanged. The real implementation lives in net_remote.c,
 * built only under CONFIG_POCKET_TANK_WIFI (firmware/main/CMakeLists.txt).
 */
#include "net_remote.h"

#include <stddef.h>

void net_remote_start(void) {}

void net_remote_poll(tank_t *t) { (void)t; }

bool net_remote_active(void) { return false; }

void net_remote_reply(const char *s, int n) { (void)s; (void)n; }

bool net_remote_take_line(char *out, int cap) { (void)out; (void)cap; return false; }

void net_remote_post_snapshot(const uint8_t *frame, size_t n) { (void)frame; (void)n; }

const char *net_remote_token(void) { return ""; }

void net_remote_token_reset(void) {}

void net_remote_disconnect(void) {}
