# Security

## Reporting a vulnerability

Please report security problems privately, not in a public issue: on GitHub, open the
repository's **Security** tab and choose **Report a vulnerability**
(<https://github.com/arguingbananas/a2picoMb-dataport/security/advisories/new>). Include what you
found, how to reproduce it, and which commit you used.

This is an experiment maintained by one person in their spare time. You'll get a first reply
within 14 days, and a fix or a plan for one once the problem is understood. Only the `main`
branch is supported.

## What the firmware and tools trust, and what they don't

- **Clips come from the Apple II bus**, and in the Wi-Fi build also from the network. An upload is checked before it is used: the header
  (format, frame count, length within the buffer) and a CRC-32 over the payload. The card's decoder
  (`dataport/clipdec.c`) checks every run against the frame and the payload, and refuses a malformed
  frame rather than writing past its buffers.
- **USB (the USB-DEV variants) sends, it doesn't take data.** The card sends its audio and a
  telemetry line on the serial port; whatever the host writes to that port is discarded, except in the
  Wi-Fi build, which takes three commands there (set, forget and show the network). Setting the
  port to 1200 baud reboots the card into the RP2350's boot loader (for updates in place). Anyone who
  can reach the card's USB, or press its BOOTSEL button, can replace the firmware: keep its USB on a
  machine you control.
- **The Wi-Fi build (experimental, not in releases) trusts its network.** Anyone on it can send clips and
  live streams to TCP port 6502, with no password and no encryption, and so change what a player on the
  Apple II shows; a clip is checked as above, a live stream not at all, so a player must not trust what
  is in it. The network can't be changed from the network, only over USB. The Wi-Fi password is kept in
  the card's flash unencrypted: anyone with the card in hand can read it out. `dpwifi.py forget` erases
  it. The card also answers pings and mDNS (its name). Don't open port 6502 to the internet.
- **The Apple II has no memory protection.** Programs running on it, players included, can do
  anything on it, and can make the card play any sound or clip. The `dpplayd` player checks the
  byte stream it reads and stops instead of writing outside the hi-res page if it gets out of step.
- **The host tools** (`tools/*.py`) read files you give them and talk to the Apple II through an
  a2kit receiver; they evaluate no input as code and pass external programs (ffmpeg and the sound
  tools) their arguments as a list.
- **Not in scope:** the Apple II's own ROMs and hardware, the A2Pico hardware and its boot loader,
  and the libraries this firmware is built on (the a2pico library, the Pico SDK, TinyUSB, BTstack, the CYW43 driver, lwIP):
  report those upstream. A problem in the Mockingboard part that a2picoMb shares is welcome here
  too; we'll pass it on to a2picoMb.
