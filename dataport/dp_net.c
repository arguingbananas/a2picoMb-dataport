/*
 * Data port over the network: see dp_net.h. Runs on Core 0, in the main loop. Core 1 owns the upload
 * state, so beginning and ending an upload are requests to it (dp_net_step() in dataport.h), and each
 * step here waits for the one before to be done.
 * SPDX-License-Identifier: MIT
 */
#include <string.h>
#include <hardware/sync.h>

#include "dataport.h"
#include "dp_net.h"
#if A2PICOMB_OTA
#include "ota.h"
#include "ota_update.h"
#endif

static enum { S_IDLE, S_HEADER, S_BEGIN, S_DATA, S_PAD, S_COMMIT, S_CHECK, S_REPLY, S_DONE, S_FIRMWARE } step;
static uint8_t head[DPN_HEADER];
static uint32_t got, length, result;        // bytes of the header or the data so far
static bool live, abort_due;
static bool endless;                        // live, until the computer says it was all
static bool asked;                          // the request this step makes is with Core 1

static uint32_t le32(const uint8_t *p) {
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) {
        p[i] = (uint8_t)(v >> (8 * i));
    }
}

static void finish(uint32_t r) {
    result = r;
    step = S_REPLY;
}

// The upload is still ours (the 6502 may begin one of its own at any time, and that one wins)
static bool ours(void) {
    return dp_up_gen == dp_net_gen;
}

void dpn_open(void) {
    step = S_HEADER;
    got = 0;
    live = false;
    endless = false;
    asked = false;
}

void dpn_close(void) {
    // Drop what was begun (dpn_reply() does it, as Core 1 may still be busy with the begin). Not
    // before the begin is asked for: the upload there now is an earlier one, and complete.
    if ((step == S_BEGIN && asked) || step == S_DATA || step == S_PAD || (step == S_COMMIT && !asked)) {
        abort_due = true;
    }
#if A2PICOMB_OTA
    if (step == S_FIRMWARE) {
        ota_cancel();
    }
#endif
    step = S_IDLE;
}

bool dpn_wants_data(void) {
    return step == S_HEADER || (step == S_DATA && !live) || step == S_FIRMWARE;
}

bool dpn_end(bool all) {
    if (!endless || step == S_DONE) {
        return false;
    }
    if (all && step == S_DATA) {
        step = S_PAD;
    }
    return true;
}

static void header_done(void) {
    uint32_t spare = head[6] | head[7] | le32(head + 12);
    length = le32(head + 8);
    got = 0;
    if (memcmp(head, "A2DN", 4) != 0 || head[4] != 1 || spare != 0) {
        finish(DPN_BAD_REQUEST);
    } else if (head[5] == 'S' && length == 0) {
        finish(DPN_OK);
    } else if (head[5] == 'U' && length > DP_CLIP_MAX) {
        finish(DPN_TOO_BIG);                // refused before it can harm the clip that is there
    } else if ((head[5] == 'U' && length > 0) || head[5] == 'L') {
        live = head[5] == 'L';
        endless = length == 0;
        step = S_BEGIN;
#if A2PICOMB_OTA
    } else if (head[5] == 'F') {
        uint32_t r = ota_begin(length);
        if (r == OTA_OK) {
            step = S_FIRMWARE;
        } else {
            finish(r);
        }
    } else if (head[5] == 'R' && length == 0) {
        finish(!ota_ready() ? OTA_BAD : ota_in_use() ? OTA_BUSY : OTA_OK);
        if (result == OTA_OK) {
            ota_restart();
        }
    } else if (head[5] == 'I' && length == 0) {
        finish(DPN_OK);
#endif
    } else {
        finish(DPN_BAD_REQUEST);
    }
}

// Room in the live ring. One page always stays free, so that full and empty look different.
static uint32_t live_room(void) {
    uint32_t used = (dp_live_wr + DP_LIVE_RING - *(volatile uint32_t *)&dp_spos) % DP_LIVE_RING;
    return used >= DP_LIVE_RING - 256 ? 0 : DP_LIVE_RING - 256 - used;
}

static void live_put(const uint8_t *data, uint32_t n) {
    uint32_t wr = dp_live_wr, first = DP_LIVE_RING - wr;
    if (first > n) {
        first = n;
    }
    if (data) {
        memcpy(dp_clipbuf + 16 + wr, data, first);          // 16: where $C0nE starts
        memcpy(dp_clipbuf + 16, data + first, n - first);
    } else {
        memset(dp_clipbuf + 16 + wr, 0, first);             // the last page's filling: never wraps
    }
    __dmb();
    dp_live_wr = (wr + n) % DP_LIVE_RING;
}

uint32_t dpn_data(const uint8_t *data, uint32_t len) {
    uint32_t n = 0;
    if (step == S_HEADER) {
        while (n < len && got < DPN_HEADER) {
            head[got++] = data[n++];
        }
        if (got == DPN_HEADER) {
            header_done();
        }
        return n;
    }
    if (step == S_REPLY || step == S_DONE || step == S_IDLE) {
        return len;                         // answered (or refused) already: nothing more is wanted
    }
#if A2PICOMB_OTA
    if (step == S_FIRMWARE) {
        n = ota_data(data, len);
        got += n;
        return n;
    }
#endif
    if (step != S_DATA) {
        return 0;                           // Core 1 hasn't begun it yet: offer it again
    }
    if (!ours()) {
        finish(DPN_TAKEN_OVER);
        return len;
    }
    n = len;
    if (!endless && n > length - got) {
        n = length - got;
    }
    if (live) {
        uint32_t room = live_room();
        if (n > room) {
            n = room;
        }
        live_put(data, n);
    } else {
        // If the 6502 begins an upload during this, its first bytes may be overwritten: the card's
        // CRC check then says the clip is bad, and it is sent again.
        memcpy(dp_clipbuf + got, data, n);
    }
    got += n;
    if (!endless && got == length) {
        step = live ? S_PAD : S_COMMIT;
    }
    return n;
}

// Give Core 1 a request once it has done the last one
static bool ask(uint32_t req) {
    if (dp_net_req != DP_REQ_NONE) {
        return false;
    }
    __dmb();
    dp_net_req = req;
    return true;
}

bool dpn_reply(uint8_t reply[DPN_HEADER]) {
    if (abort_due) {
        if (!ask(DP_REQ_ABORT)) {
            return false;
        }
        abort_due = false;
    }
    if (dp_net_req != DP_REQ_NONE) {
        return false;                       // Core 1 hasn't got to it yet
    }
    __dmb();
    switch (step) {
    case S_BEGIN:
        if (!asked) {
            dp_net_live = live;
            asked = ask(DP_REQ_BEGIN);
        } else {
            asked = false;
            step = S_DATA;
        }
        return false;
    case S_PAD:
        if (!ours()) {
            finish(DPN_TAKEN_OVER);
        } else {
            uint32_t fill = -dp_live_wr & 0xFF;
            if (fill > live_room()) {
                return false;
            }
            live_put(NULL, fill);
            step = S_COMMIT;
        }
        return false;
    case S_COMMIT:
        if (!asked) {
            dp_net_len = got;
            asked = ask(DP_REQ_COMMIT);
        } else {
            asked = false;
            step = S_CHECK;
        }
        return false;
    case S_CHECK:
        if (!ours()) {
            finish(DPN_TAKEN_OVER);
        } else if (dp_up_state != DP_UP_CHECKING) {
            finish(live || dp_up_state == DP_UP_OK ? DPN_OK : DPN_BAD_CLIP);
        }
        return false;
    case S_REPLY:
        memset(reply, 0, DPN_HEADER);
        memcpy(reply, "A2DN", 4);
        reply[4] = 1;
        reply[5] = (uint8_t)result;
        reply[6] = (uint8_t)dp_up_state;
        put32(reply + 8, length || endless ? got : dp_up_len);      // (neither: a status request)
        put32(reply + 12, dp_nframes);
#if A2PICOMB_OTA
        if (head[5] == 'I' && result == DPN_OK) {
            put32(reply + 8, ota_version());
            put32(reply + 12, ota_state());
        }
#endif
        step = S_DONE;
        return true;
#if A2PICOMB_OTA
    case S_FIRMWARE: {
        uint32_t r = ota_work();
        if (r != OTA_MORE) {
            finish(r);
        }
        return false;
    }
#endif
    default:
        return false;
    }
}
