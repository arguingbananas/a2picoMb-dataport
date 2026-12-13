# Changelog

Releases are numbered `<a2picoMb version>-dp<N>`: the a2picoMb release they are built on, and the
data port revision. a2picoMb's own changes are in its
[releases](https://github.com/shunkita/a2picoMb/releases).

## Unreleased

## 2026-12-11-dp2

- AY register writes are played at the time the 6502 made them. They used to be applied all at once
  at the start of each audio block (~1.45 ms on USB), so anything that writes faster than that, like
  sample playback through the volume registers (Mockingboard speech and drum players), came out as a
  coarse alias: an 8 kHz voice was cut to one level per block. Music sounds the same, now about 3.5 ms
  behind the Apple II on USB (a block plus a 2 ms margin; more over Bluetooth, which renders a
  whole packet, 15-20 ms, at once). `tests/hardware/ay_samples.py` checks it on a real Apple II.
  If the audio stalls with the stream still open, writes are applied at once rather than dropped.
  SSI-263 speech isn't delayed the same way yet, so a phoneme starts about 3.5 ms (USB) or 20 ms
  (Bluetooth) before AY sound written at the same moment.
- Bluetooth: the SBC encoder is primed with one silent frame when the speaker agrees its settings, so
  the frame length is known before the first packet (it used to read 0 until then).
- Bluetooth build: audio is sent at the right pace on speakers that take more than 5 SBC frames per
  packet (it used to play up to ~40% fast and drop out), and a packet no longer runs one byte over
  the speaker's limit.

## 2026-12-11-dp1

- First release, built on a2picoMb 2026-12-11 (with its VIA `$FFFF` timer fix, #16, from `main`).
- The data port alongside the Mockingboard (build option `A2PICOMB_DATAPORT`, file
  `a2picoMb-USB-DEV-DP_<version>.uf2`): clip uploads checked by CRC, the `$C800` block window for
  players where the card decodes, and the `$C0nE` byte stream for players where the Apple II decodes.
- An upload begun while the card is finishing its check of the last one is no longer lost (the old
  verdict used to overwrite the new upload's state).
- The a2pico library is pinned to a commit with the Lite W warm-restart fix (oliverschmidt/a2pico#4),
  so the card keeps working after an update in place.
- A new upload starts the `$C800` window at block 0 of the new clip, even for a player that doesn't
  restart it first (it used to carry on from the old clip's position).
