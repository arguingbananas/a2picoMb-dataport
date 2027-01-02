# Changelog

Releases are numbered `<a2picoMb version>-dp<N>`: the a2picoMb release they are built on, and the
data port revision. a2picoMb's own changes are in its
[releases](https://github.com/shunkita/a2picoMb/releases).

## Unreleased

- Fixed, in Wi-Fi builds only: Ctrl-Reset pressed just as the card saved or erased its Wi-Fi network (about 50 ms)
  could stop the card until the power was switched off. It now waits until the card has finished.
- New: programs on the Apple II can read the firmware's version, whether it has Wi-Fi, and the largest clip it takes
  (`$Cn14-$Cn3F`, see the README). `tools/dpinfo` finds the card's slot and shows them.
- New, in Wi-Fi builds only: choose the card's Wi-Fi network on the Apple II itself, with no USB cable. `tools/dpsetup` lists
  the networks the card hears and takes the password from the Apple II's keyboard.
- New: **start programs from the card itself**, with no disk, serial cable or computer: one line at the BASIC prompt brings up a
  menu that plays the clip on the card, sets up Wi-Fi (in Wi-Fi builds), shows what the card is, and starts
  [a2kit](https://github.com/arguingbananas/a2kit)'s receiver, so a2kit needs no boot disk either. See the README.
- Built with the Raspberry Pi Pico SDK 2.3.1 (was 2.2.0): fixes in its timers, and newer Wi-Fi and Bluetooth drivers.

## 2026-12-11-dp4

In the firmware of this release: 225 MHz, and the radio recognised after a late start. Wi-Fi, updates over it and the
crash report are build options that it doesn't include; the rest is tools and the Bluetooth build.

- New, experimental: **the data port over Wi-Fi**, for cards with the radio (build option `A2PICOMB_WIFI`,
  off by default; `a2picoMb-USB-DEV-DP-WIFI_<VERSION>.uf2`). A computer on the network can put a clip on
  the card in a fraction of a second instead of about a minute, and stream live data to the Apple II, of any
  length or without an end (from a camera, say). New tools `dpwifi.py` and `dplive`. The other builds are unchanged. See the README for its
  security: port 6502 has no password, and the Wi-Fi password is stored unencrypted.
- New: **fast motion with sound** over Wi-Fi (`dpmotion`, `dpmotion_run.py`): only the bytes that changed are sent, so
  simple animation runs at up to 58 new hi-res pictures a second with sound (60 without), without tearing.
- New: **live video with sound** over Wi-Fi (`dpav`, `dpav_run.py`): 7.49 hi-res pictures and 6,239 sound samples
  a second, without tearing, both by the 6502, the sound on the Mockingboard.
- New: **crash report** (build option `A2PICOMB_CRASH_REPORT`, off by default; USB builds). If the firmware
  crashes or Core 0 hangs, the card restarts by itself and says where it happened on its USB serial port.
  Without it, the sound and USB just stop until the power is switched off.
- New, experimental: **signed firmware updates over Wi-Fi** (build option `A2PICOMB_OTA`, off by default, with
  `A2PICOMB_WIFI`; `dpwifi.py sign` and `update`). The card keeps two firmwares: a new one goes into the slot not in
  use, starts on trial, and if it doesn't work the card goes back to the one before by itself. It takes only a
  higher version, signed (Ed25519) with the key its firmware was built with. See the README, "Updates over Wi-Fi".
- The chip runs at 225 MHz instead of 200, at 1.15 V. With Wi-Fi busy, 17 of 792 timer test runs had a
  read answered too late at 200 MHz, none of 792 at 225.
- The card recognises its radio also when the firmware starts later than usual after power-on.
- The data port's tools, 6502 players, demo maker and clip tests are now in this repository
  (`tools/`, `demo/`, `tests/clips`), moved from a2pico-dataport with their history; see
  `tools/README.md`. CI runs the clip tests and assembles the 6502 programs. The firmware is unchanged.
- `make SLOT=n` in `tools/` and `tests/hardware` now builds for slot n: it was ignored, and every
  program was built for slot 5.
- `dpplay2` and `dpplaymv` give up after 0.7 s, with a message from their runners, when the card holds no
  clip for them. They used to hang the Apple II.
- The players' runners play the whole clip by default, whatever its length (they assumed 319 frames);
  `gif2clip.py` takes a folder of frames, as its help said; and `dpplaymv_run.py` no longer leaves its
  recorders running when a run fails.
- `dpplaymv_run.py --alsa DEVICE` records the sound straight from the card instead of through PipeWire,
  which can drop bits of it.
- Bluetooth: a packet never holds more than 15 SBC frames, the most its header can count. A speaker that
  asks for very small frames would have lost most of the sound.

## 2026-12-11-dp3

- Data port builds answer reads of the `$C800-$CBFF` window by DMA instead of Core 1 (build option
  `A2PICOMB_DMA_WINDOW`, on by default; `-DA2PICOMB_DMA_WINDOW=OFF` builds
  `a2picoMb-USB-DEV-DP-NODMA_<VERSION>.uf2`, where Core 1 serves the window as before). A PIO state
  machine sees each read and DMA copies the byte from the ring to the bus, so window reads no longer
  wait for whatever Core 1 is doing; measured on a II+, they are ready about 290 ns before the Apple
  II takes them. Core 1 only tells the state machine which block the window shows. The idea is from
  kue-m's mockingboard-pico; see `docs/design/dma-read-table.md`. Tested only on an A2Pico2 Lite W:
  on the A2Pico2 or a Lite without the radio, if the data port's pictures come out wrong, build with
  `-DA2PICOMB_DMA_WINDOW=OFF` and please open an issue.
- A replay test (`tests/host/test_replay.c`, run with the host tests and in CI): three recordings of
  Mockingboard music (a tune, a 60 Hz frame player's drums, envelopes and noise, and sample playback)
  are played through the firmware's own sound code and must come out exactly as known good output
  does, so a change that subtly alters how real tunes sound fails. `tests/hardware/replay_check.py`
  plays the same recordings on an Apple II and checks the card's sound against the known good output.
- The 6522 timers are cycle-exact: the card counts the Apple II's clock in hardware (a PIO state
  machine and DMA, `infra/phi0`) and works each timer out from the count, instead of counting the
  timers down on Core 1 once per cycle. A free-running Timer 1 now times out every latch + 2 cycles,
  as the datasheet gives (it was one short), IFR is set in the cycle the counter reads `$FFFF` (it
  was one late), timers starting from `$FFFF` run the full 65,537 cycles, and no cycle is lost while
  Core 1 is busy. Mockingboard and data port reads answer sooner (the worst case by
  `tests/timing/read_latency.py` is 69 estimated cycles for most registers, down from 88).
  `tests/hardware/viatimer_check.py` checks every timer register against the datasheet on a real
  Apple II. The counter idea is from kue-m's mockingboard-pico.
- A T1L-H write no longer re-arms a one-shot Timer 1 that has fired: as on a 6522, only a T1C-H
  write does (it still clears the T1 flag). Software that writes the next period into the latch
  after the time-out no longer gets a spurious interrupt at the next reload.
- Ctrl-Reset can no longer leave /IRQ asserted with no flag behind it: the reset interrupt now only
  asks for the reset, and Core 1 carries it out between its other steps, so it can't land in the
  middle of an interrupt line update that then undoes it.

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
