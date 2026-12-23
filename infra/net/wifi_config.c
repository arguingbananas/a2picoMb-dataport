/*
 * The Wi-Fi network's record and commands: see wifi_config.h.
 * SPDX-License-Identifier: MIT
 */
#include "wifi_config.h"

#include <string.h>

#define MAGIC "A2WF"

static uint32_t crc32(const uint8_t *p, uint32_t n) {
    uint32_t c = 0xFFFFFFFFu;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) {
            c = c & 1 ? c >> 1 ^ 0xEDB88320u : c >> 1;
        }
    }
    return ~c;
}

static int digit(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

// Hex digits into text of at most 'max' characters, up to a space or the end. A zero byte is refused
// (these are C strings). Returns the length, or -1; *line moves past the digits.
static int unhex(const char **line, char *out, int max) {
    const char *p = *line;
    int n = 0;
    while (*p && *p != ' ') {
        int hi = digit(p[0]), lo = hi < 0 ? -1 : digit(p[1]);
        if (lo < 0 || n == max || (hi | lo) == 0) {
            return -1;
        }
        out[n++] = (char)(hi << 4 | lo);
        p += 2;
    }
    out[n] = 0;
    *line = p;
    return n;
}

wifi_cmd_t wifi_parse(const char *line, wifi_network_t *net) {
    if (strncmp(line, "wifi ", 5) != 0) {
        return WIFI_CMD_NONE;
    }
    line += 5;
    if (strcmp(line, "status") == 0) {
        return WIFI_CMD_STATUS;
    }
    if (strcmp(line, "forget") == 0) {
        return WIFI_CMD_FORGET;
    }
    if (strncmp(line, "set ", 4) != 0) {
        return WIFI_CMD_BAD;
    }
    line += 4;
    memset(net, 0, sizeof *net);
    if (unhex(&line, net->ssid, WIFI_SSID_MAX) < 1 || *line++ != ' ') {
        return WIFI_CMD_BAD;
    }
    if (strcmp(line, "-") == 0) {
        return WIFI_CMD_SET;
    }
    int n = unhex(&line, net->pass, WIFI_PASS_MAX);
    return n >= 8 && *line == 0 ? WIFI_CMD_SET : WIFI_CMD_BAD;
}

void wifi_record_make(uint8_t record[WIFI_RECORD], const wifi_network_t *net) {
    memset(record, 0, WIFI_RECORD);
    memcpy(record, MAGIC, 4);
    memcpy(record + 8, net, sizeof *net);
    uint32_t crc = crc32(record + 8, WIFI_RECORD - 8);
    for (int i = 0; i < 4; i++) {
        record[4 + i] = (uint8_t)(crc >> (8 * i));
    }
}

bool wifi_record_read(const uint8_t *record, wifi_network_t *net) {
    uint32_t crc = record[4] | (uint32_t)record[5] << 8 | (uint32_t)record[6] << 16 | (uint32_t)record[7] << 24;
    if (memcmp(record, MAGIC, 4) != 0 || crc32(record + 8, WIFI_RECORD - 8) != crc) {
        return false;
    }
    memcpy(net, record + 8, sizeof *net);
    return net->ssid[0] && !net->ssid[WIFI_SSID_MAX] && !net->pass[WIFI_PASS_MAX];
}
