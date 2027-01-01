/*
 * Commands from the Apple II: see dp_cmd.h.
 * SPDX-License-Identifier: MIT
 */
#include "dp_cmd.h"

#include <string.h>
#include <hardware/sync.h>

volatile uint32_t dp_cmd, dp_cmd_done, dp_cmd_state = DP_CMD_IDLE;
volatile uint32_t dp_cmd_len, dp_cmd_pos;
// In the scratch bank below Core 1's stack, which has room: the main memory is nearly full
char __scratch_x("dp_cmd") dp_cmd_line[DP_CMD_MAX + 1];
char __scratch_x("dp_cmd") dp_cmd_text[DP_CMD_ANSWER];      // always with a 0 at its end
static uint32_t taken;

// ---- Core 1 ---- (in the scratch bank too)

void __noinline __scratch_x("dp_cmd_write") dp_cmd_write(uint32_t reg, uint32_t data) {
    if (reg == 0xD) {
        dp_cmd = ((dp_cmd & ~3u) + 4) | (data & 3);
    } else if (dp_cmd_done == dp_cmd && dp_cmd_state == DP_CMD_TYPING) {
        uint32_t n = dp_cmd_len;
        if (n < DP_CMD_MAX) {
            dp_cmd_line[n] = (char)data;
        }
        if (n <= DP_CMD_MAX) {              // DP_CMD_MAX + 1: too long
            dp_cmd_len = n + 1;
        }
    }
}

// ---- Core 0 ----

void dp_cmd_finish(uint32_t state, const char *text) {
    if (dp_cmd_done == taken) {
        return;                             // answered already: it is Core 1's now
    }
    memset(dp_cmd_line, 0, sizeof dp_cmd_line);     // it may hold a password
    if (text != dp_cmd_text) {
        strncpy(dp_cmd_text, text, sizeof dp_cmd_text - 1);
    }
    dp_cmd_len = dp_cmd_pos = 0;
    dp_cmd_state = state;
    __dmb();
    dp_cmd_done = taken;
}

bool dp_cmd_take(const char **line) {
    uint32_t now = dp_cmd;
    if (now == taken) {
        return false;
    }
    bool typed = dp_cmd_done == taken && dp_cmd_state == DP_CMD_TYPING;
    taken = now;
    __dmb();
    *line = NULL;
    if ((now & 3) == DP_CMD_RUN) {
        uint32_t n = dp_cmd_len;
        if (typed && n && n <= DP_CMD_MAX) {
            dp_cmd_line[n] = 0;
            *line = dp_cmd_line;
        }
        return true;
    }
    dp_cmd_finish((now & 3) == DP_CMD_BEGIN ? DP_CMD_TYPING : DP_CMD_IDLE, "");
    return false;
}
