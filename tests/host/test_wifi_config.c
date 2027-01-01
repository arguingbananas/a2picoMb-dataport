/*
 * Host tests for the Wi-Fi network's commands and its record in flash (infra/net/wifi_config.c).
 *   make -C tests/host
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include <stdlib.h>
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

    /* from the Apple II: the networks it can hear, and picking one */
    static wifi_heard_t heard;
    char text[WIFI_HEARD_TEXT];
#define HEAR(s, rssi, locked) wifi_heard_add(&heard, (const uint8_t *)(s), sizeof(s) - 1, rssi, locked)
    wifi_heard_text(&heard, text);
    CHECK(!text[0] && wifi_parse_slot("wifi pick 0 -", &heard, &net) == WIFI_CMD_BAD, "none");
    HEAR("Home", -70, true); HEAR("Cafe", -50, false); HEAR("Home", -80, true); HEAR("", -10, true); HEAR("\0\0", -10, true);
    HEAR("caf\xC3\xA9\r", -60, true); HEAR("Hom", -90, false);
    wifi_heard_text(&heard, text);
    CHECK(!strcmp(text, "-Cafe\r*caf???\r*Home\r-Hom\r"), "the strongest first, each once: '%s'", text);
    HEAR("Home", -40, true);
    wifi_heard_text(&heard, text);
    CHECK(!strcmp(text, "*Home\r-Cafe\r*caf???\r-Hom\r"), "a stronger access point moves it up: '%s'", text);
    CHECK(wifi_parse_slot("wifi pick 2 70617373776f7264", &heard, &net) == WIFI_CMD_SET && !strcmp(net.ssid, "caf\xC3\xA9\r")
          && !strcmp(net.pass, "password"), "picked, with its real name");
    CHECK(wifi_parse_slot("wifi pick 1 -", &heard, &net) == WIFI_CMD_SET && !strcmp(net.ssid, "Cafe") && !net.pass[0], "an open one");
    static const char *const no[] = { "", "wifi", "hello", "wifi pick", "wifi pick ", "wifi pick 0", "wifi pick 0 ", "wifi pick 0 -",
        "wifi pick 4 -", "wifi pick g -", "wifi pick 10 -", "wifi pick 0 616263", "wifi pick 0 70617373776f7264 ", "wifi scan ", "wifi set 41" };
    for (unsigned i = 0; i < sizeof no / sizeof *no; i++) {
        CHECK(wifi_parse_slot(no[i], &heard, &net) == WIFI_CMD_BAD, "refused from the Apple II: '%s'", no[i]);
    }
    CHECK(wifi_parse_slot("wifi scan", &heard, &net) == WIFI_CMD_SCAN && wifi_parse("wifi scan", &net) == WIFI_CMD_BAD
          && wifi_parse("wifi pick 1 -", &net) == WIFI_CMD_BAD, "scan and pick: only from the Apple II");
    CHECK(wifi_parse_slot("wifi set 41 -", &heard, &net) == WIFI_CMD_SET && wifi_parse_slot("wifi status", &heard, &net) == WIFI_CMD_STATUS
          && wifi_parse_slot("wifi forget", &heard, &net) == WIFI_CMD_FORGET, "the others: both");
    heard.n = 0;
    for (int i = 0; i < 60; i++) {                              /* more than fit, in a mixed order, with 32-character names */
        char name[40];
        snprintf(name, sizeof name, "%032d", i * 7 % 30);
        wifi_heard_add(&heard, (const uint8_t *)name, 32, -30 - i * 7 % 30 - (i >= 30), true);
    }
    int right = heard.n == WIFI_HEARD_MAX;
    for (int i = 0; i < heard.n; i++) right &= atoi(heard.list[i].ssid) == i && heard.list[i].rssi == -30 - i;
    wifi_heard_text(&heard, text);
    CHECK(right && strlen(text) == WIFI_HEARD_TEXT - 1, "the 16 strongest of many, %d characters", (int)strlen(text));
    HEAR("new", -31, false);
    CHECK(heard.n == 16 && !strcmp(heard.list[2].ssid, "new") && atoi(heard.list[15].ssid) == 14, "a new one pushes the weakest out");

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
