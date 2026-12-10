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
#endif
