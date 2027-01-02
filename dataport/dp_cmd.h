/*
 * Commands from the Apple II (Wi-Fi builds): a program sends the card a line of text and reads its answer.
 *   $C0nD  write: 1 = begin a command, 2 = run what was sent, 3 (or 0) = cancel. Each wipes what was sent before
 *          it, or once it has run
 *   $C0nC  write: the next character, while $C0n8 is DP_CMD_TYPING (ignored otherwise)
 *   $C0n8  read: DP_CMD_*
 *   $C0n9  read: the next character of the answer; 0 at its end, and while there is none
 * After each write to $C0nD wait until $C0n8 isn't DP_CMD_BUSY. Ctrl-Reset cancels.
 * What was sent can't be read back. The commands are infra/net/wifi_config.h's.
 *
 * Core 1 only moves single characters. dp_cmd counts the writes to $C0nD (with the written value in its low 2 bits)
 * and Core 0 sets dp_cmd_done to the one it has dealt with. Until they are equal the card is busy and Core 1 leaves
 * all the rest to Core 0; while they are equal Core 0 does.
 * SPDX-License-Identifier: MIT
 */
#ifndef DP_CMD_H
#define DP_CMD_H

#include <stdbool.h>
#include <stdint.h>
#include <pico/stdlib.h>

#define DP_CMD_MAX 210                      // characters in a command
#define DP_CMD_ANSWER 560                   // with the 0 at its end
enum { DP_CMD_IDLE, DP_CMD_BUSY, DP_CMD_TYPING, DP_CMD_OK, DP_CMD_REFUSED };
enum { DP_CMD_BEGIN = 1, DP_CMD_RUN = 2, DP_CMD_CANCEL = 3 };

extern volatile uint32_t dp_cmd, dp_cmd_done, dp_cmd_state;
extern volatile uint32_t dp_cmd_len, dp_cmd_pos;
extern char dp_cmd_line[DP_CMD_MAX + 1];
extern char dp_cmd_text[DP_CMD_ANSWER];

// ---- Core 1 ----

void dp_cmd_write(uint32_t reg, uint32_t data);     // $C0nC, $C0nD (not inline: it isn't pressed for time)

static __always_inline void dp_cmd_cancel(void) {   // the same as writing 0 to $C0nD. For the /RESET handler:
    dp_cmd = (dp_cmd & ~3u) + 4;                    // in board()'s loop it made every Mockingboard read a cycle slower
}

static __always_inline uint32_t dp_cmd_read(uint32_t reg) {     // $C0n8, $C0n9
    bool mine = dp_cmd_done == dp_cmd;
    if (reg == 0x8) {
        return mine ? dp_cmd_state : DP_CMD_BUSY;
    }
    uint32_t pos = dp_cmd_pos, c = mine ? (uint8_t)dp_cmd_text[pos] : 0;
    if (c) {
        dp_cmd_pos = pos + 1;
    }
    return c;
}

// ---- Core 0 ----

// Whether something has been written to $C0nD since the last call. Beginning and cancelling are dealt with here. For
// a command to run, *line gets it (until dp_cmd_finish()), or NULL when there is none that could be one.
bool dp_cmd_take(const char **line);
// The answer to the command last taken: DP_CMD_OK or DP_CMD_REFUSED, and its text (which may be in dp_cmd_text
// already: it is Core 0's from dp_cmd_take() until this). Wipes the command.
void dp_cmd_finish(uint32_t state, const char *text);

#endif
