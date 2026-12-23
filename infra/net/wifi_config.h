/*
 * The Wi-Fi network the card joins: the record kept in flash, and the commands that set it, sent by
 * tools/dpwifi.py over the card's USB serial port (Diagnostics):
 *   wifi set <SSID in hex> <password in hex, or - for an open network>
 *   wifi forget
 *   wifi status
 * No Pico SDK here, so tests/host/test_wifi_config.c runs it on a computer.
 * SPDX-License-Identifier: MIT
 */
#ifndef WIFI_CONFIG_H
#define WIFI_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#define WIFI_SSID_MAX 32
#define WIFI_PASS_MAX 63                    // a WPA2 passphrase is 8 to 63 characters
#define WIFI_LINE_MAX 210                   // the longest command: "wifi set ", 64 + 1 + 126 digits
#define WIFI_RECORD 256                     // one flash page

typedef struct {
    char ssid[WIFI_SSID_MAX + 1];
    char pass[WIFI_PASS_MAX + 1];           // "" for an open network
} wifi_network_t;

typedef enum { WIFI_CMD_NONE, WIFI_CMD_SET, WIFI_CMD_FORGET, WIFI_CMD_STATUS, WIFI_CMD_BAD } wifi_cmd_t;

// A line from the USB port. Lines that don't start with "wifi " are WIFI_CMD_NONE: a terminal's echo
// of the card's own output, or a modem manager's probing.
wifi_cmd_t wifi_parse(const char *line, wifi_network_t *net);

void wifi_record_make(uint8_t record[WIFI_RECORD], const wifi_network_t *net);
bool wifi_record_read(const uint8_t *record, wifi_network_t *net);

#endif
