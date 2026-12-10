/* brain_reply.h — pure parser for the cloud /decide reply body.
 *
 * No ESP-IDF, no NVS, no net stack: the same file compiles on the host gate
 * and in the firmware. The reply body carries four fields only (goal,
 * urgency, confidence, runner_up); it never rides the device state line or
 * the per-device token, so it is safe to echo in the throttled warning.
 */
#ifndef BRAIN_REPLY_H
#define BRAIN_REPLY_H
#include "tank.h"
#include <stdbool.h>

/* Parse the reply JSON body into `out`.
 *
 * Returns true on a valid reply; `out` then holds the accepted goal.
 * Returns false otherwise and sets *reason to a short static string:
 *   "empty reply"             — body NULL / empty / whitespace only
 *   "goal out of range"       — goal missing (read as -1) or outside 0..GOAL_COUNT-1
 *   "urgency out of range"    — urgency missing / non-finite / outside 0..9
 *   "confidence out of range" — confidence missing / non-finite / outside 0..1
 *   "runner_up out of range"   — runner_up missing (read as -1) / outside 0..GOAL_COUNT
 * A missing key reads as -1 (int) or -1.0 (float), matching the old parser.
 */
bool brain_reply_parse(const char *body, goal_t *out, const char **reason);

#endif
