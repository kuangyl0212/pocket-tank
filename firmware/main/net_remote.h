/* net_remote.h — Wi-Fi TCP transport for the companion link (Task 11, design §5.4).
 *
 * One client on the station's IP, port CONFIG_POCKET_TANK_REMOTE_PORT. The
 * remote task owns the socket and never touches tank_t; it only pushes parsed
 * command lines into the remote line ring. The tank task drains that ring on
 * the same dispatch path as the BLE console, posts encoded snapshots to the
 * one-slot mailbox, and replies ride a small TX ring. The live tank_t still
 * has a single writer: the tank task.
 *
 * Threading:
 *   remote task  -> remote_lines_feed(s_lines), drains TX ring + snapshot slot
 *   tank task    -> remote_lines_pop, net_remote_reply, net_remote_post_snapshot
 * The shared rings/slots are guarded by the module portMUX; the socket lives
 * only in the remote task.
 */
#ifndef NET_REMOTE_H
#define NET_REMOTE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tank.h"

/* Start the remote task (idempotent). Safe to call from boot; it only listens
 * once the station has an IP and the RAM gate passes. */
void net_remote_start(void);

/* Tank task, once per frame: offer the snapshot to the throttle slot and post
 * the due frame to the TX mailbox. Does not touch the socket. */
void net_remote_poll(tank_t *t);

/* A client is connected and authenticated (READY): STAT/EVT/TANK yield to it,
 * reply lines are dual-sent. */
bool net_remote_active(void);

/* Reply line into the TX ring (drop oldest if full). No malloc, no log. */
void net_remote_reply(const char *s, int n);

/* Next parsed remote command line (NUL-terminated), or false when drained. */
bool net_remote_take_line(char *out, int cap);

/* Post an encoded snapshot frame to the one-slot mailbox (latest wins). */
void net_remote_post_snapshot(const uint8_t *frame, size_t n);

/* The 32-hex companion auth token (loaded from NVS; generated on first use).
 * It rides the `link token` reply only — never a normal log line. */
const char *net_remote_token(void);

/* Rotate the token, store it, and drop the connected client (re-AUTH required). */
void net_remote_token_reset(void);

/* Ask the remote task to close the client. Never closes a socket from another
 * task; the remote task itself does close(). */
void net_remote_disconnect(void);

#endif
