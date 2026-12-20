/* ble_event.h — compact BLE event lines for the companion app (Task 1).
 * Pure C formatter plus a notice heartbeat state machine, no IDF deps;
 * host-tested by firmware/host_test/ble_event_host.c.
 *
 * Lines are one JSON object per '\n'-terminated string: sd (the sand-dollar
 * feed), nt (a notice up/heartbeat), nx (the current notice is gone). The
 * wire keys are the Android app's parse contract.
 */
#ifndef BLE_EVENT_H
#define BLE_EVENT_H

#include <stdbool.h>
#include <stdint.h>
#include "notice.h"
#include "setup.h"
#include "octopus.h"
#include "render.h"

/* Worst-case `evt ui` line. Adversarial all-INT32_MIN recipe measures 499 bytes
   + NUL (prefix+setup ~115 + octo 25×11 digits + 24 commas 299 + breed 83 +
   `}\n` 2); the plan's narrow-uid budget was 468. Cap insufficient: buf[0] =
   '\0', return 0, no state advance. */
#define BLE_UI_EVENT_CAP 512

/* 返回写入字节数（不含 NUL），cap 不够返回 0 且 buf[0] = 0 */
int ble_event_sd(char *buf, int cap, int n);
int ble_event_notice(char *buf, int cap, int kind, int fish, uint32_t bit, float left_s);
int ble_event_notice_gone(char *buf, int cap);
/* snd cue mirror line: `name` must match [a-z0-9_]{1,24}; pitch <= 0 / gain < 0
 * fall back to 256; stop 行只带 `"stop":1`。返回写入字节数（不含 NUL），
 * cap 不够或名字非法返回 0 且 buf[0] = 0。 */
int ble_event_sound(char *buf, int cap, const char *name, int pitch, int gain, bool stop);

typedef struct {
    bool up;            /* a notice was up on the last step */
    bool has_sent;      /* the current up notice has been sent at least once */
    int kind;
    int fish;
    uint32_t bit;
    int64_t last_us;    /* timestamp of the last sent line, for the 1 s heartbeat */
} ble_event_notice_state_t;

/* 纯状态机：nt 为 notice_current() 的结果。返回写入字节数（不含 NUL）：
 * > 0 = buf 里有一条要发的行；0 = 不发（cap 不足或状态未变，状态不推进）。
 * 规则：换 kind/fish/bit 立刻发；同一公告每 1_000_000 us 心跳一次；
 * nt 变 NULL 且之前是 up，发一次 nx；cap 不够时返回 0 且不推进状态。 */
int ble_event_notice_step(ble_event_notice_state_t *st, const notice_t *nt,
                          int64_t now_us, char *buf, int cap);

/* ---- the ui snapshot line (Task F1 commit 2) ----
 * A compact mirror of the live touch state the App's tank view renders from.
 * `sel` = open card (fish slot, visitor RENDER_CARD_*; -1 none), `tool` = one
 * of TOOL_HAND / TOOL_SPONGE / TOOL_SCISSORS, `modal` = the current popup id or
 * "", pill/lock/night the real board state bits. The step machine emits one
 * frame on any change and a 1 s heartbeat while unchanged; quiet otherwise. */
typedef struct {
    bool has_sent;
    int sel;
    int tool;
    const char *modal;
    bool pill;
    bool lock;
    bool night;
    setup_view_t setup;
    int octo[OCTO_MIRROR_N];
    int breed[BREED_MIRROR_N];
    int64_t last_us;
} ble_event_ui_state_t;

/* 纯状态机:返回 > 0 = buf 里有一条要发的行;0 = 不发(cap 不足或未变化,状态不推进).
 * 任一字段变化立刻发;同一状态每 1_000_000 us 心跳一次. `octo` 是 25 个八爪鱼镜像
 * 整数(见 octopus.h octo_mirror_t);`breed` 是 6 个育种镜像整数 `[on,set,a,pa,pb,say]`
 * (on/set/say 0|1;a/pa/pb 是 uint32 uid 的 int 位型);NULL 或不足 6 个时尾部补 0,
 * 相同状态比较纳入 breed. */
int ble_event_ui_step(ble_event_ui_state_t *st, int sel, int tool, const char *modal,
                       bool pill, bool lock, bool night, const setup_view_t *setup,
                       int64_t now_us, char *buf, int cap,
                       const int *octo, int octo_n,
                       const int *breed, int breed_n);

/* EVT（notice / ui）什么时候推：BLE 有订阅者，或 Wi-Fi TCP 处于 READY。
 * STAT 用的就是这条口径（ble_bridge.c:536）。 */
static inline bool ble_event_stream_on(bool ble_subscribed, bool remote_active) {
    return ble_subscribed || remote_active;
}

#endif
