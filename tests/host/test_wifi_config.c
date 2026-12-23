/*
 * Host tests for the Wi-Fi network's commands and its record in flash (infra/net/wifi_config.c).
 *   make -C tests/host
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include <string.h>
#include "wifi_config.h"

static int checks, failures;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); \
                              printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void) {
    wifi_network_t net, back;
    CHECK(wifi_parse("wifi set 4d79206e6574 70617373776f7264", &net) == WIFI_CMD_SET, "set");
    CHECK(!strcmp(net.ssid, "My net") && !strcmp(net.pass, "password"), "'%s' '%s'", net.ssid, net.pass);
    CHECK(wifi_parse("wifi set C3A9 -", &net) == WIFI_CMD_SET && !strcmp(net.ssid, "\xC3\xA9") && !net.pass[0],
          "any bytes in a name; an open network");
    CHECK(wifi_parse("wifi status", &net) == WIFI_CMD_STATUS && wifi_parse("wifi forget", &net) == WIFI_CMD_FORGET,
          "status, forget");

    static const char *const ignored[] = { "", "AT", "[USB-DEV] stream=1 rb=512", "[WIFI] connected ip=", "wifi", "WIFI status" };
    for (unsigned i = 0; i < sizeof ignored / sizeof *ignored; i++) {
        CHECK(wifi_parse(ignored[i], &net) == WIFI_CMD_NONE, "ignored: '%s'", ignored[i]);
    }
    static const char *const bad[] = { "wifi ", "wifi reset", "wifi set", "wifi set ", "wifi set 41", "wifi set 41 ",
        "wifi set  -", "wifi set 4 -", "wifi set 4g -", "wifi set 00 -", "wifi set 41 --", "wifi set 41 61626364656667",
        "wifi set 41 6162636465666768 ", "wifi set 41 616263646566670", "wifi set 41 61626364650066676869",
        "wifi status ", "wifi forget x" };
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) {
        CHECK(wifi_parse(bad[i], &net) == WIFI_CMD_BAD, "refused: '%s'", bad[i]);
    }

    /* the longest, and one more of each */
    char line[400];
    for (int extra = 0; extra < 3; extra++) {
        int s = WIFI_SSID_MAX + (extra == 1), p = WIFI_PASS_MAX + (extra == 2);
        strcpy(line, "wifi set ");
        for (int i = 0; i < s; i++) strcat(line, "53");
        strcat(line, " ");
        for (int i = 0; i < p; i++) strcat(line, "50");
        CHECK(wifi_parse(line, &net) == (extra ? WIFI_CMD_BAD : WIFI_CMD_SET), "%d and %d characters", s, p);
        if (!extra) {
            CHECK(strlen(line) <= WIFI_LINE_MAX && strlen(net.ssid) == 32 && strlen(net.pass) == 63, "fits");
            back = net;
        }
    }

    uint8_t record[WIFI_RECORD];
    wifi_record_make(record, &back);
    CHECK(wifi_record_read(record, &net) && !memcmp(&net, &back, sizeof net), "the record reads back");
    int accepted = 0;
    for (int i = 0; i < WIFI_RECORD * 8; i++) {
        record[i / 8] ^= 1 << i % 8;
        accepted += wifi_record_read(record, &net);
        record[i / 8] ^= 1 << i % 8;
    }
    CHECK(accepted == 0, "a record with any one bit wrong is refused (%d were not)", accepted);
    memset(record, 0xFF, sizeof record);
    CHECK(!wifi_record_read(record, &net), "erased flash is no network");
    memset(&back, 'x', sizeof back);
    wifi_record_make(record, &back);
    CHECK(!wifi_record_read(record, &net), "text without an end is refused");

    printf("Wi-Fi settings host tests: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
