/*
 * The Wi-Fi network the card joins: the record kept in flash, and the commands that set it, sent by
 * tools/dpwifi.py over the card's USB serial port (Diagnostics):
 *   wifi set <SSID in hex> <password in hex, or - for an open network>
 *   wifi forget
 *   wifi status
 * and by programs on the Apple II (dataport/dp_cmd.h), which also have
 *   wifi scan
 *   wifi pick <a network the scan found: 1 hex digit, from 0> <password in hex, or ->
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

typedef enum { WIFI_CMD_NONE, WIFI_CMD_SET, WIFI_CMD_FORGET, WIFI_CMD_STATUS, WIFI_CMD_SCAN, WIFI_CMD_BAD } wifi_cmd_t;

// A line from the USB port. Lines that don't start with "wifi " are WIFI_CMD_NONE: a terminal's echo
// of the card's own output, or a modem manager's probing.
wifi_cmd_t wifi_parse(const char *line, wifi_network_t *net);

// The networks the card can hear, the strongest first, each name once
#define WIFI_HEARD_MAX 16
#define WIFI_HEARD_TEXT (WIFI_HEARD_MAX * (WIFI_SSID_MAX + 2) + 1)
typedef struct {
    struct { char ssid[WIFI_SSID_MAX + 1]; bool locked; int16_t rssi; } list[WIFI_HEARD_MAX];
    int n;
} wifi_heard_t;

void wifi_heard_add(wifi_heard_t *heard, const uint8_t *ssid, uint32_t len, int rssi, bool locked);
// A line for each: '*' (needs a password) or '-', the name as wifi_shown() gives it, a carriage return
void wifi_heard_text(const wifi_heard_t *heard, char text[WIFI_HEARD_TEXT]);

// A name with anything but plain printable characters shown as '?'
void wifi_shown(char out[WIFI_SSID_MAX + 1], const char *ssid);

// A line from the Apple II: wifi_parse()'s commands, WIFI_CMD_SCAN, and pick, which gives WIFI_CMD_SET
// with the name taken from 'heard'. Here a line that isn't a command is WIFI_CMD_BAD too.
wifi_cmd_t wifi_parse_slot(const char *line, const wifi_heard_t *heard, wifi_network_t *net);

void wifi_record_make(uint8_t record[WIFI_RECORD], const wifi_network_t *net);
bool wifi_record_read(const uint8_t *record, wifi_network_t *net);

#endif
