/*
 * Data port over the network, Core 0: the protocol a computer uses to put a clip on the card, or to
 * stream live data to the 6502, over one TCP connection. No network code here (that is
 * infra/net/wifi.c), so tests/host/test_dp_net.c runs it on a computer.
 *
 * The computer sends a 16-byte header, then 'length' bytes:
 *   "A2DN", version (1), command, 2 zero bytes, length (u32, little-endian), 4 zero bytes
 *   command 'U': a clip (a2pc.py or a2pd.py), checked by the card as one uploaded by the 6502 is
 *           'L': live data for $C0nE, of any length; the card takes it as fast as the 6502 reads it.
 *                A last page that isn't full is filled up with zeros. Length 0: endless, or not known
 *                yet; the data ends when the computer closes its sending side (shutdown(SHUT_WR)).
 *                With DPN_INPUT instead of the first zero byte (flags), what a program on the Apple II writes to
 *                $C0n4-$C0n7 comes back meanwhile, see below. The last 4 bytes then say how often to
 *                tell how far the 6502 has read, in bytes (at least 256, and when all is read; 0: only along with the rest)
 *           'S': status only (length 0)
 *   and in a build with two firmware slots (A2PICOMB_OTA, infra/ota/ota_update.h):
 *           'F': a firmware for the slot not in use, signed (ota_update.h says how it is laid out)
 *           'R': start the firmware just sent (length 0); the answer comes a second before the restart
 *           'I': which firmware runs (length 0): in the answer, version for bytes, slot and state for frames
 * and the card answers once, with 16 bytes, when the clip is checked or the live data all taken
 * (bytes received: of an endless stream, modulo 2^32):
 *   "A2DN", version (1), result (DPN_*), $C0nA's state, 0, bytes received (u32), frames (u32)
 * The computer then closes the connection.
 * Before that, with DPN_INPUT, any number of these, 20 bytes each, the first at once:
 *   "A2IN", version (1), number of keys (0-6), joystick (2 directions), buttons (bits 0-2; bit 7: there is
 *   a joystick), keys lost so far (modulo 256), the keys (6), bytes of the stream read by the 6502 (u32)
 * Keys come once each and in order. Those from before the stream began are dropped.
 * SPDX-License-Identifier: MIT
 */
#ifndef DP_NET_H
#define DP_NET_H

#include <stdbool.h>
#include <stdint.h>

#define DPN_HEADER 16
#define DPN_EVENT 20
#define DPN_INPUT 1                         // a flag in the header
enum { DPN_OK, DPN_BAD_CLIP, DPN_TAKEN_OVER, DPN_TOO_BIG, DPN_BAD_REQUEST };     // then OTA_* in ota_update.h

void dpn_open(void);                        // a computer has connected
void dpn_close(void);                       // it has gone; an unfinished upload is dropped
uint32_t dpn_data(const uint8_t *data, uint32_t len);   // bytes from it; returns how many were taken
bool dpn_reply(uint8_t reply[DPN_HEADER]);  // call often: true once, when there is an answer to send
// Keys, joystick and progress for the computer. True: 'event' is to be sent; call dpn_event_sent() once it is on
// its way, or it is offered again. Not after the answer.
bool dpn_event(uint8_t event[DPN_EVENT]);
void dpn_event_sent(void);
bool dpn_wants_data(void);                  // it is the computer's turn (for a time-out)
// The computer has closed its sending side. Call often from then on, with 'all' once dpn_data() has taken
// everything that came before that. False: close the connection; true: an endless stream's end, answer to come.
bool dpn_end(bool all);

#endif
