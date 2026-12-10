/* brain_reply.c — pure parser for the cloud /decide reply body.
 *
 * Two small field readers over the JSON line, no cJSON: strstr the quoted
 * key, skip to ':', convert. Robust to spaces and key order. A missing key
 * reads as -1 (int) / -1.0 (float), the same shape the old inline parser in
 * net_brain.c used. No ESP-IDF, no net stack, no state line, no token here.
 */
#include "brain_reply.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int field_int(const char *body, const char *key) {
    char pat[24]; snprintf(pat, sizeof pat, "\"%s\"", key);
    const char *p = strstr(body, pat);
    if (!p) return -1;
    p = strchr(p, ':');
    if (!p) return -1;
    return atoi(p + 1);
}

static float field_float(const char *body, const char *key) {
    char pat[24]; snprintf(pat, sizeof pat, "\"%s\"", key);
    const char *p = strstr(body, pat);
    if (!p) return -1.0f;
    p = strchr(p, ':');
    if (!p) return -1.0f;
    return (float)atof(p + 1);
}

bool brain_reply_parse(const char *body, goal_t *out, const char **reason) {
    const char *why = "empty reply";   /* NULL / empty / whitespace only */
    if (body) {
        const char *p = body;
        while (isspace((unsigned char)*p)) p++;
        if (*p != '\0') {
            int goal = field_int(body, "goal");
            float urg = field_float(body, "urgency");
            float conf = field_float(body, "confidence");
            int runner_up = field_int(body, "runner_up");

            if (goal < 0 || goal >= GOAL_COUNT) {
                why = "goal out of range";
            } else if (!isfinite(urg) || urg < 0.0f || urg > 9.0f) {
                why = "urgency out of range";
            } else if (!isfinite(conf) || conf < 0.0f || conf > 1.0f) {
                why = "confidence out of range";
            } else if (runner_up < 0 || runner_up > GOAL_COUNT) {
                why = "runner_up out of range";
            } else {
                why = NULL;
                if (out) {
                    out->id = (goal_id_t)goal;
                    out->urgency = urg;
                    out->confidence = conf;
                    out->runner_up = (goal_id_t)runner_up;
                }
            }
        }
    }
    if (reason) *reason = why;
    return why == NULL;
}
