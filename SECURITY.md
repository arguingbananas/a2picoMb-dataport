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
  is in it. A computer that sends a live stream can ask for what a program on the Apple II writes to `$C0n4`-`$C0n7`
  (keys and joystick, `dataport/dp_input.h`): programs must not put secrets there, and `dpsetup` doesn't. The network can't be changed from the network, only over USB or by a program on
  the Apple II: any program there can make the card forget its network or join another (`dataport/dp_cmd.h`), but none can
  read the password back, and the card wipes what it was sent after each command and at Ctrl-Reset. The Wi-Fi password is kept in
  the card's flash unencrypted: anyone with the card in hand can read it out. `dpwifi.py forget` erases
  it. The card also answers pings and mDNS (its name). Don't open port 6502 to the internet.
- **Updates over Wi-Fi (`A2PICOMB_OTA`, experimental, not in releases) trust one key.** The card takes a firmware from the
  network only if it is signed (Ed25519) with the private key that belongs to the public key it was built
  with, and only a higher version than the one that runs, so that an old signed firmware can't bring its faults
  back. Every 4 KB is checked against the signature before it is written. Anyone on the network can still
  try, and can send the card a newer firmware you signed; after 8 updates in a row it takes one every 10 minutes, to spare the flash. The
  private key never goes near the card: keep it safe. If it gets out, send an update with a new key, or
  switch the network off (`dpwifi.py forget`). The firmware isn't secret, and this doesn't protect against
  someone at the card's USB or BOOTSEL.
- **The Bluetooth build pairs without asking.** It connects to a speaker in pairing mode with nothing to confirm,
  and accepts encryption keys down to 7 bytes, because some older speakers offer no more. It sends only the
  card's sound, but someone in radio range could make the link easier to listen in on.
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
