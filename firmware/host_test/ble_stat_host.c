/* ble_stat_host.c — host test for the 1 Hz stat JSON serializer (Task A4).
 *   cc -O1 -std=c11 -o ble_stat_host ble_stat_host.c ../main/ble_stat.c && ./ble_stat_host
 * Pins the exact shape the Android app parses (plan Task A4/A2: keys f,hu,pe,rd,ni,al,sd,tr,fps,br,vo).
 */
#include <stdio.h>
#include <string.h>
#include "../main/ble_stat.h"

static int fails;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n  got: \"%s\"\n", (msg), got); fails++; } } while (0)

static char got[256];

/* the exact one-true shape: {"f":2,"hu":3.4,"pe":0,"rd":1,"ni":0,"al":630,"sd":120,"tr":1,"fps":14.1,"br":55,"vo":40} */
static void test_full_shape(void) {
    ble_stat_json(got, (int)sizeof got, 2, 3.4f, 0, 1, 0, 630, 120, 1, 14.1f, 55, 40);
    CHECK(!strcmp(got, "{\"f\":2,\"hu\":3.4,\"pe\":0,\"rd\":1,\"ni\":0,\"al\":630,\"sd\":120,\"tr\":1,\"fps\":14.1,\"br\":55,\"vo\":40}"),
          "full shape matches the pinned keys and order");
}

/* a small cap still yields a NUL-terminated prefix, never an overrun */
static void test_truncation(void) {
    ble_stat_json(got, 20, 2, 3.4f, 0, 1, 0, 630, 120, 1, 14.1f, 55, 40);
    CHECK(strlen(got) < 20, "truncated: fits under the cap");
}

/* an empty tank: hu 0.0, night flag as given; brightness/volume full */
static void test_zero_fish(void) {
    ble_stat_json(got, (int)sizeof got, 0, 0.0f, 0, 0, 1, 0, 0, 0, 0.0f, 100, 100);
    CHECK(!strcmp(got, "{\"f\":0,\"hu\":0.0,\"pe\":0,\"rd\":0,\"ni\":1,\"al\":0,\"sd\":0,\"tr\":0,\"fps\":0.0,\"br\":100,\"vo\":100}"),
          "zero tank keeps the same shape");
}

int main(void) {
    test_full_shape();
    test_truncation();
    test_zero_fish();
    if (fails) { printf("ble_stat_host FAIL (%d)\n", fails); return 1; }
    printf("ble_stat_host PASS\n");
    return 0;
}
