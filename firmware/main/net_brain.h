/* net_brain.h — cloud fish brain advisor (CONFIG_POCKET_TANK_WIFI build only).
 *
 * Same mailbox shape as advisor_llm_esp.h: the advisor call returns at once,
 * the async HTTP exchange runs on a FreeRTOS worker pinned to core 1, so the
 * tank/director task never blocks on the network. When the station has no IP
 * or no per-device token is stored, net_brain_ready() is false and the tank
 * falls back to the local LLM / rules without a restart.
 */
#ifndef NET_BRAIN_H
#define NET_BRAIN_H
#include "tank.h"
#include <stdbool.h>
/* 云端鱼脑（CONFIG_POCKET_TANK_WIFI 构建）：worker 在 core 1，advisor 从不阻塞。 */
bool   net_brain_init(void);        /* 建 worker；失败 false */
bool   net_brain_ready(void);       /* worker 在 且 站点已拿到 IP（廉价，允许 ≤1s 缓存） */
void   net_brain_boot_join(void);   /* 有保存凭据 -> net_port_connect_start；无凭据 no-op */
goal_t net_brain_advisor(const tank_t *t, int fish_idx, bool request);  /* 与 advisor_fn 同签名 */

/* Snapshot of the last /decide outcomes for the status line and `brain status`.
 * Read under the existing g_mx; safe to call any time. When the worker never
 * started: ok/fail 0, http 0, goal/ms/age_s -1.
 *   http: 0 = never requested; -1 = transport failure; otherwise the HTTP code.
 *   goal: last accepted goal id (GOAL_COUNT-1 .. 0), or -1 when none accepted.
 *   ms:   last request elapsed in ms; age_s: seconds since the last request. */
typedef struct { unsigned ok, fail; int http, goal, ms, age_s; } net_brain_stats_t;
void net_brain_stats(net_brain_stats_t *out);
#endif
