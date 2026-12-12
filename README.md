# a2picoMb-dataport

[Shunichi Kitahara's a2picoMb](https://github.com/shunkita/a2picoMb) Mockingboard firmware for the
A2Pico2, with the data port from [a2pico-dataport](https://github.com/arguingbananas/a2pico-dataport)
added: one card in one slot plays Mockingboard music and streams full-screen hi-res video to the
Apple II at the same time.

This is a separate project, maintained here, not by the a2picoMb author: please report problems
with the combined firmware in this repository's issues, not upstream. Everything a2picoMb does is
unchanged (the Mockingboard, SSI-263 speech, the Bluetooth and USB audio variants); the data port is
an extra build option. Upstream changes are merged in from time to time.

## What it adds

A build option, `A2PICOMB_DATAPORT`, that makes a third variant:

| Variant | `.uf2` File | Hardware | Audio |
| --- | --- | --- | --- |
| **USB-DEV-DP** | `a2picoMb-USB-DEV-DP_<VERSION>.uf2` | as USB-DEV | USB Audio, as USB-DEV |

USB audio only for now: the data port needs about 390 KB of RAM for an uploaded clip and its
decoding buffers, and the Bluetooth build doesn't leave that free.

The Mockingboard keeps `$Cn00-$CnFF` (its VIAs and the SSI-263). The data port uses the rest of the
slot, with `n` the slot number (`$C0n0` meaning `$C080 + 16n`):

| Address | Use |
| --- | --- |
| `$Cn10` | read: the ID `A2D3`. An access to `$Cn10-$Cn3F` claims `$C800` for the card; `$CFFF` releases it |
| `$C800-$CBFF` | read: the current 1 KB block of a decoded frame, while claimed |
| `$C0n0-$C0nD` | the stand-alone data port's registers: block stepping, upload and status (see [a2pico-dataport](https://github.com/arguingbananas/a2pico-dataport) and `dataport/dataport.h`) |
| `$C0nE` | read: the next byte of the clip's payload, for players that decode on the Apple II |
| `$C0nF` | write: rewind that byte stream |

Only `$Cn10-$Cn3F` claims `$C800`, not every slot access as in the stand-alone data port, so
Mockingboard music never puts the card on `$C800` over another card's ROM (such as the Super Serial
Card's).

Clips are uploaded over the Apple II bus; the card checks each one's header and CRC-32 before using
it. The players and clip tools are in [a2pico-dataport](https://github.com/arguingbananas/a2pico-dataport)
(`tools/`): `dpplaymv` (the card decodes, music locked to the picture) and `dpplayd` (the Apple II
decodes every frame itself from the `$C0nE` stream).

**Tested** on an Apple II+ with an A2Pico2Lite W in slot 5 and a Super Serial Card in slot 2: the
mb_core host tests and read-latency check pass (VIA reads take as long as without the data port);
a 7-hour soak played the Apple-decodes music video 522 times with every frame and every note right.

## Build

As upstream (see below), with the option on:

    cmake -B build -DA2PICOMB_AUDIO_BACKEND=USB_DEVICE -DA2PICOMB_DATAPORT=ON -DCMAKE_BUILD_TYPE=Release
    cmake --build build

The a2pico library is pinned in `CMakeLists.txt` to a commit with the Lite W warm-restart fix
([oliverschmidt/a2pico#4](https://github.com/oliverschmidt/a2pico/pull/4)), so the card keeps
working after an update in place; the Pico SDK is 2.2.0.

## Credits and license

MIT, like a2picoMb (see `LICENSE`, which keeps a2picoMb's copyright lines). Built on:

- [a2picoMb](https://github.com/shunkita/a2picoMb) by Shunichi Kitahara (MIT), the whole Mockingboard
  firmware, which in turn uses [ayumi](https://github.com/true-grue/ayumi) by Peter Sovietov for the
  AY-3-8910s and Robert Elmer's SSI-263 speech code (both MIT; notices in the source files);
- [a2pico](https://github.com/oliverschmidt/a2pico) by Oliver Schmidt (MIT), the bus library, and the
  [Pico SDK](https://github.com/raspberrypi/pico-sdk) (BSD-3-Clause), with TinyUSB and BTstack as
  that SDK provides them (BTstack is used by the Bluetooth variant only; see its own license);
- [a2pico-dataport](https://github.com/arguingbananas/a2pico-dataport) (MIT), the data port.

The rest of this file is a2picoMb's own README.

## a2picoMb (upstream README)

Single-slot Mockingboard sound card emulator for the Apple II based on the Raspberry Pi RP2350 (`a2pico2`).

### Features

- Single Mockingboard card emulation: 2x 6522 VIA (`$Cn00-$Cn0F`, `$Cn80-$Cn8F`) and 2x AY-3-8913 PSG (`ayumi`, VIA #0 = Left, VIA #1 = Right)
- SSI-263A speech synthesis (`$Cn40-$Cn7F`, VIA #1 CA1 handshake)
- Two audio output variants: Bluetooth A2DP Source (`BT`) and USB Audio Class 2.0 (`USB-DEV`)

### Firmware Variants

| Variant | `.uf2` File | Supported Hardware | Audio Output | LED |
| --- | --- | --- | --- | --- |
| **BT** | `a2picoMb-BT_<VERSION>.uf2` | Pico 2 W / A2Pico2Lite W or A2Pico2 WE (CYW43 radio required) | Bluetooth A2DP (44.1 kHz stereo SBC) | ON when connected, OFF when disconnected |
| **USB-DEV** | `a2picoMb-USB-DEV_<VERSION>.uf2` | Pico 2 / A2Pico2Lite or A2Pico2 (or Pico 2 W / A2Pico2Lite W or A2Pico2 WE) | USB Audio Class 2.0 stereo input (`48 kHz`, 16-bit) | Not used |

### How to Use

#### Bluetooth A2DP (`a2picoMb-BT_<VERSION>.uf2`)

1. Flash `a2picoMb-BT_<VERSION>.uf2` to an A2Pico2Lite W or A2Pico2 WE and put your Bluetooth speaker in pairing mode.
2. Insert the card into an Apple II expansion slot and power on.
3. Wait for the onboard LED to turn on (A2DP connected), then launch Mockingboard software.

#### USB Audio Device (`a2picoMb-USB-DEV_<VERSION>.uf2`)

1. Flash `a2picoMb-USB-DEV_<VERSION>.uf2` to an A2Pico2Lite, A2Pico2Lite W, A2Pico2 or A2Pico2 WE.
2. Insert the card into an Apple II expansion slot, connect the Pico USB port to your host PC, and power on.
3. Select `A2PicoMb USB Audio (<id>)` (`48 kHz`, 16-bit stereo) as the host audio input.
4. Launch Mockingboard software on the Apple II.
