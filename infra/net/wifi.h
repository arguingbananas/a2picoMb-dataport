/*
 * The data port over Wi-Fi (build option A2PICOMB_WIFI): joins the network set over USB or from the Apple II, and takes
 * clips and live data on TCP port 6502 (dataport/dp_net.h has the protocol). With no network set, or
 * on a card without the radio, the radio stays off.
 * SPDX-License-Identifier: MIT
 */
#ifndef WIFI_H
#define WIFI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void wifi_init(void);                       // after a2pico_init() and the audio sink
bool wifi_joined(void);                     // on the network now
void wifi_stop(void);                       // leave it, before a restart
void wifi_task(void);                       // Core 0: call from the main loop
// Run the main loop (which never returns) on a stack of its own in main memory; interrupts keep the
// usual one. lwIP can need over 3 KB (an mDNS name conflict), and right below Core 0's usual stack is
// Core 1's: running over it would take the Apple II down. With this one's limit set, it can't.
void wifi_run(void (*main_loop)(void)) __attribute__((noreturn));

// From the USB interrupt (usb_dev_telemetry.c): a byte that came in on the Diagnostics port, and the
// next line to send there, if any ("" otherwise).
void wifi_usb_byte(uint8_t c);
const char *wifi_usb_line(void);
void wifi_usb_line_sent(void);

// In infra/audio/backend_usb_device.c: fill the sound buffer now (called between network packets).
void usb_audio_top_up(void);

#endif
