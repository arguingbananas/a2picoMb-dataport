# a2picoMb-dataport

[Shunichi Kitahara's a2picoMb](https://github.com/shunkita/a2picoMb) Mockingboard firmware for the
A2Pico2, with a data port added: one card in one slot plays Mockingboard music and streams
full-screen hi-res video to the Apple II at the same time.

This is a separate project, maintained here, not by the a2picoMb author: please report problems
with the combined firmware in this repository's issues, not upstream. Everything a2picoMb does is
unchanged (the Mockingboard, SSI-263 speech, the Bluetooth and USB audio variants); the data port is
an extra build option. Upstream changes are merged in from time to time.

## What it adds

A build option, `A2PICOMB_DATAPORT`, that makes a third variant, and `A2PICOMB_WIFI`, which makes a fourth:

| Variant | `.uf2` File | Hardware | Audio |
| --- | --- | --- | --- |
| **USB-DEV-DP** | `a2picoMb-USB-DEV-DP_<VERSION>.uf2` | as USB-DEV | USB Audio, as USB-DEV |

| **USB-DEV-DP-WIFI** | `a2picoMb-USB-DEV-DP-WIFI_<VERSION>.uf2` | with the radio only: Pico 2 W / A2Pico2Lite W or A2Pico2 WE | as USB-DEV |

The third one is the data port with Wi-Fi: see "Wi-Fi" below. It is experimental, and not in the releases.

USB audio only for now: the data port needs about 390 KB of RAM for an uploaded clip and its
decoding buffers, and the Bluetooth build doesn't leave that free.

The Mockingboard keeps `$Cn00-$CnFF` (its VIAs and the SSI-263). The data port uses the rest of the
slot, with `n` the slot number (`$C0n0` meaning `$C080 + 16n`):

| Address | Use |
| --- | --- |
| `$Cn10` | read: the ID `A2D3`. An access to `$Cn10-$Cn3F` claims `$C800` for the card; `$CFFF` releases it |
| `$Cn3F` | any access: claims `$C800` for the programs on the card instead of the clip ("Starting from the card" below) |
| `$Cn14-$Cn3F` | read: what the firmware is and can do (below); zeros up to release dp4 |
| `$C800-$CBFF` | read: the current 1 KB block of a decoded frame, while claimed |
| `$C0n0` | write: next block (counted as an underrun if it isn't ready); of the programs, if they are shown |
| `$C0n1` | write: restart the clip; then poll `$C0n2`. If the programs are shown: back to their first block |
| `$C0n2` | read: 1 when the current block is ready |
| `$C0n3/4` | read: frames in the clip, low/high (0: none) |
| `$C0n5/6` | read: underruns, low/high |
| `$C0n8` | write: the next byte of an upload |
| `$C0n9` | write: 1 begins an upload, 2 commits it |
| `$C0n8/9`, `$C0nC/D` | read and write (Wi-Fi builds): commands from the Apple II, such as its Wi-Fi setup; see `dataport/dp_cmd.h` |
| `$C0nA` | read: upload status: 0 none, 1 receiving, 2 checking, 3 OK, 4 bad, 5 too big; Wi-Fi: 6 receiving, 7 live stream, 8 live stream, all received |
| `$C0n7` | read (Wi-Fi builds): 256-byte pages that can be read from `$C0nE` now, up to 255 |
| `$C0nB-D` | read: bytes received, low byte first (`$C0nB` latches) |
| `$C0nE` | read: the next byte of the clip's payload, for players that decode on the Apple II |
| `$C0nF` | write: rewind that byte stream |

Only `$Cn10-$Cn3F` claims `$C800`, not every slot access, so Mockingboard music never puts the card
on `$C800` over another card's ROM (such as the Super Serial Card's).

After the ID, a program can read what the firmware is and can do. Later firmware may add bits and use the
spare bytes:

| Address | Use |
| --- | --- |
| `$Cn14` | 1: the list is there. 0: firmware up to 2026-12-11-dp4, where the rest reads 0 too |
| `$Cn15` | what is built in: bit 0 Wi-Fi uploads and live streams, bit 1 firmware updates over Wi-Fi, bit 2 crash report, bit 3 commands from the Apple II (Wi-Fi setup), bit 5 programs on the card |
| `$Cn16/17` | the largest clip in KB, low/high |
| `$Cn18/19` | the version that updates over Wi-Fi go by, low/high (0 without them) |
| `$Cn20-$Cn3F` | the firmware's version in ASCII, with a 0 after it: the release, or `<VERSION>-dev` in a build of your own |

These reads claim `$C800` as well, so read `$CFFF` when done. [`tools/dpinfo.s`](tools/dpinfo.s) finds the card's
slot and shows all this on the Apple II; `tools/dpinfo.py` prints it on the computer.

#### Starting from the card

The card carries a few programs of its own, so it can be used with no disk, serial cable or computer. At the BASIC
prompt, with the card in slot 5:

    X=PEEK(53247): X=PEEK(50495): CALL 51200

(For another slot, the second number is 49215 + 256 * the slot. In the Monitor: `CFFF`, `C53F`, `C800G`.) A menu comes up: play
the clip on the card, Wi-Fi setup (in Wi-Fi builds), about this card, start a2kit, quit. Things to know:

- **It uses memory from `$2000` to `$8FFF`**, and page 3: save the BASIC program you are working on first.
- A clip plays once, without its music: the notes aren't in the clip. Ctrl-Reset stops it.
- The clip has to be on the card already, over Wi-Fi or through the Apple II. It is gone when the power is switched off.
- **Start a2kit** does what booting `a2kit-boot.dsk` does ([a2kit](https://github.com/arguingbananas/a2kit) 2.2.0's receiver,
  115200 baud, Super Serial Card in slot 2), and like it takes over the machine: reboot to get back to BASIC.
- With an 80-column card, go back to 40 columns first.

Clips are uploaded over the Apple II bus; the card checks each one's header and CRC-32 before using
it. The players and clip tools are in [`tools/`](tools/README.md): `dpplay2` (video alone),
`dpplaymv` (the card decodes, music locked to the picture) and `dpplayd` (the Apple II decodes every
frame itself from the `$C0nE` stream).

**Sample playback through the AY** (every variant): the card plays each AY register write at the
time the 6502 made it, so Mockingboard speech and drum players, which rewrite a channel's volume
thousands of times a second, sound as they would on a real Mockingboard. a2picoMb applies the writes
once per audio block (~1.45 ms), which turns such sound into a coarse alias. Music is unchanged, and
plays about 3.5 ms behind the Apple II on USB. See `tests/hardware/ay_samples.py`.

**Cycle-exact 6522 timers** (every variant): the card counts the Apple II's clock in hardware (a PIO
state machine on PHI0, mirrored into RAM by DMA), and works each VIA timer out from that count, so a
timer read gives the value a real 6522 would in that very cycle, and Core 1 no longer does any work on
every cycle (it only acts when a timer runs out). a2picoMb counted the timers down once per cycle,
which made a free-running Timer 1 one cycle short per period and could lose cycles while Core 1 was
busy. `tests/hardware/viatimer_check.py` checks every timer register against the datasheet, cycle by
cycle, on a real Apple II.

**Tested** on an Apple II+ with an A2Pico2Lite W in slot 5 and a Super Serial Card in slot 2: the
mb_core host tests and read-latency check pass (VIA reads take as long as without the data port);
a 7-hour soak played the Apple-decodes music video 522 times with every frame and every note right.

### Wi-Fi (experimental)

On a card with the radio, the `USB-DEV-DP-WIFI` firmware (`-DA2PICOMB_WIFI=ON`) takes clips from a
computer on the network instead of through the Apple II's serial line, and can feed the `$C0nE` byte
stream live, for video or data of any length, or without an end. The Mockingboard, USB audio and everything above work as
before. On an Apple II+ with an A2Pico2 Lite W, December 2026:

| | through the serial line | Wi-Fi |
| --- | --- | --- |
| a 210 KB clip | 53 s | under 0.3 s |
| a stream read by the 6502 | 11.5 KB/s | as fast as the 6502 reads: 96 KB/s of raw hi-res pictures, 11.7 a second |

`tools/dpsetup` chooses the network on the Apple II itself, with no USB cable; `tools/dpwifi.py` does it over
the card's USB cable, and sends clips and streams;
`dplive` shows live pictures. See [`tools/README.md`](tools/README.md#wi-fi). Things to know:

- **Anyone on the same network can send the card a clip or a stream**: port 6502 has no password. They
  can't change its settings. Use it on a network you trust.
- **Any program on the Apple II can change or erase the card's network**, as `dpsetup` does. None can read the
  password back.
- **The Wi-Fi password is stored in the card's flash, not encrypted.** `dpsetup` or `dpwifi.py forget` erases it;
  putting other firmware on the card doesn't.
- 2.4 GHz networks with a WPA2 or WPA3 password, or open ones. No network is set at first, and the radio
  stays off until one is.
- While the network is busy, a read of a VIA in the very cycle its timer runs out can, rarely, be answered
  too late, so that the 6502 reads a wrong value. With the timers' interrupts on, 1 to 3 in 100 runs of
  the VIA timer test (369 reads each, aimed at that moment) had one, at the rate of a live stream as well;
  with interrupts off, none had. See `tests/README.md`, "Under Wi-Fi traffic".
- Only tested on an A2Pico2 Lite W, on one Apple II+, with one access point, WPA2.

### Updates over Wi-Fi (experimental)

With `-DA2PICOMB_OTA=ON` as well, the card takes new firmware over the network, signed with your own key, and
goes back to the one before by itself if the new one doesn't work. You build and sign it yourself: the
releases don't have this. It needs Python 3, and OpenSSL 3 for the key and the signing.

**Once:**

1. Make a key pair, outside this folder. The first command asks for a passphrase:

       (umask 077; openssl genpkey -algorithm ed25519 -aes256 -out ~/ota-private.pem)
       openssl pkey -in ~/ota-private.pem -pubout -out ~/ota-public.pem

   The public key goes into the firmware. Keep the private one to yourself, with a copy somewhere safe:
   without it the card can only be updated by USB, and anyone who has it, and its passphrase, can make
   firmware your card accepts.
2. Build version 1:

       cmake -B build-ota -DA2PICOMB_AUDIO_BACKEND=USB_DEVICE -DA2PICOMB_DATAPORT=ON -DA2PICOMB_WIFI=ON \
             -DA2PICOMB_OTA=ON -DA2PICOMB_OTA_KEY=$HOME/ota-public.pem -DA2PICOMB_OTA_VERSION=1 -DCMAKE_BUILD_TYPE=Release
       cmake --build build-ota

3. Put the card into its boot loader (step 1 under "Use") and copy `build-ota/two-slots.uf2` to its drive. The drive
   goes away and comes back. Then copy `build-ota/a2picoMb-USB-DEV-DP-WIFI-OTA_<VERSION>.uf2` to it. If the drive
   doesn't come back, the card has started a firmware left over in a slot: put it into its boot
   loader again, and copy the second file.
4. Set the network as in [`tools/README.md`](tools/README.md#wi-fi), if the card doesn't have it yet. The card's
   USB serial port should say `[OTA] slot A version 1.1 kept`.

**Each update:** build with a higher `A2PICOMB_OTA_VERSION` (1 to 65535), sign, and send it while the Apple II isn't
using the card:

    python3 tools/dpwifi.py sign --key ~/ota-private.pem build-ota/a2picoMb-USB-DEV-DP-WIFI-OTA_<VERSION>.uf2
    python3 tools/dpwifi.py update --host a2pico-1234.local build-ota/a2picoMb-USB-DEV-DP-WIFI-OTA_<VERSION>.uf2

It takes about 5 seconds to send, and the card is back some 20 seconds later. Its restart resets the
Mockingboard and drops the clip on the card, and until it is back the Apple II can't use the card. Things to know:

- A new firmware is on trial until it has run for 5 seconds and is on the network again. If it isn't within a minute, or stops,
  the card goes back to the one before.
- An update that breaks off, or a power-off in the middle, leaves the firmware that runs as it was. Send it again.
- An older or equal version is refused: build it again with a higher number, or put it on by USB.
- To change the key, send an update signed with the old key and built with the new one.
- **To go back to a firmware without this**, a release for example, don't copy it to the drive as it is: the card would
  put it into a slot, and the Apple II may then not start. Run `python3 infra/ota/leave_slots.py FIRMWARE.uf2 back.uf2`
  and copy `back.uf2`.
- It can't be combined with the crash report (`A2PICOMB_CRASH_REPORT`) yet.
- Only tested on an A2Pico2 Lite W, on one Apple II+.

## Build

You need:

- the [Raspberry Pi Pico SDK](https://github.com/raspberrypi/pico-sdk) **2.3.1**, cloned with its
  submodules, and its path in `PICO_SDK_PATH` (or `-DPICO_SDK_FETCH_FROM_GIT=ON` to let CMake fetch
  it);
- CMake 3.13 or newer, git, and the Arm GNU toolchain (`arm-none-eabi-gcc` with newlib; CI uses
  Ubuntu 24.04's `gcc-arm-none-eabi`, `libnewlib-arm-none-eabi` and `libstdc++-arm-none-eabi-newlib`).

Then:

    git clone -b 2.3.1 --recurse-submodules https://github.com/raspberrypi/pico-sdk.git ~/pico-sdk
    export PICO_SDK_PATH=~/pico-sdk
    cmake -B build -DA2PICOMB_AUDIO_BACKEND=USB_DEVICE -DA2PICOMB_DATAPORT=ON -DCMAKE_BUILD_TYPE=Release
    cmake --build build             # -> build/a2picoMb-USB-DEV-DP_<VERSION>.uf2
    make -C tests/host              # host unit tests and the replay test, a few seconds

The data port's `$C800-$CBFF` window is answered by DMA instead of Core 1
(`docs/design/dma-read-table.md`). That needs ENBL (the A2Pico2 and the Lite W); on a Lite without
the radio the firmware serves the window from Core 1 by itself. Add `-DA2PICOMB_DMA_WINDOW=OFF` to
leave the window to Core 1 on every board (`a2picoMb-USB-DEV-DP-NODMA_<VERSION>.uf2`). The DMA
window has only been tested on an A2Pico2 Lite W; on other boards, try the NODMA build if pictures
come out wrong, and please open an issue. Add `-DA2PICOMB_WIFI=ON` for the Wi-Fi variant. Leave out `-DA2PICOMB_DATAPORT=ON` for upstream's plain
USB-DEV firmware, or use `-DA2PICOMB_AUDIO_BACKEND=BTSTACK` for the Bluetooth one (without the data
port). `tests/README.md` describes all the tests.

`-DA2PICOMB_OTA=ON`, with the Wi-Fi variant, is described under "Updates over Wi-Fi" above.

`-DA2PICOMB_CRASH_REPORT=ON` (USB builds) makes the card restart by itself after a crash or a hang, and say
where it happened to any program that opens its serial port (`[CRASH] ...`, after half a second). The
Mockingboard and the clip on the card are reset with it, so what the Apple II was playing stops.

The a2pico library is pinned in `CMakeLists.txt` to a commit with the Lite W warm-restart fix
([oliverschmidt/a2pico#4](https://github.com/oliverschmidt/a2pico/pull/4)), so the card keeps
working after an update in place. The CI workflow pins the Pico SDK by commit.

## Use

1. Copy `a2picoMb-USB-DEV-DP_<VERSION>.uf2` to the card: hold BOOTSEL while plugging its USB in, or,
   if a USB-DEV firmware is already on it, set its serial port to 1200 baud
   (`stty -F /dev/ttyACM0 1200` on Linux) and it restarts as a USB drive. Copy the file onto that drive.
2. Put the card in a free slot. Mockingboard software works as with a2picoMb; connect the card's USB
   to a computer and choose `A2PicoMb USB Audio` as an audio input to hear it. **Mind the power:**
   the card's USB connects the computer's 5 V to the Apple II's, so don't leave it connected while
   the Apple II is off, or use a USB power-blocking adapter (data only) in the cable.
3. For video, use the tools in [`tools/`](tools/README.md) (they talk to the Apple II through an
   [a2kit](https://github.com/arguingbananas/a2kit) receiver on a Super Serial Card, and run from an
   a2kit checkout). For example, with the card in slot 5 and `PATH` this repository's folder:

       make -C PATH/tools SLOT=5                                           # the 6502 programs (cc65)
       python3 PATH/tools/gif2clip.py clip.gif clip.a2pc --raw clip.bin    # convert a GIF
       python3 PATH/tools/dpload.py --port /dev/ttyS0 clip.a2pc            # upload it (checked by CRC)
       python3 PATH/tools/dpplay2_run.py --port /dev/ttyS0 --clip clip.bin

   `tools/README.md` also covers video with Mockingboard music (`dpplaymv`, `dpplayd`).

[a2kit](https://github.com/arguingbananas/a2kit) itself works on any Apple II with a serial card and
doesn't need this one, but its Mockingboard features (recorded sound in shows, music under video,
`narrate`) play on this card: give a2kit the card's slot. Recorded sound and `narrate` need release
`2026-12-11-dp2` or later, which plays each AY write on time.

## Known limitations

These come from a2picoMb and are left as upstream has them:
- **Bluetooth pairing isn't remembered** across power cycles: BTstack's flash writes are refused
  while Core 1 serves the bus, which is the safe outcome (Core 1 can't be paused for a flash erase).
  Pair the speaker again after power-on.
- **6522 timer details:** T2 keeps counting down in pulse-counting mode (PB6 isn't wired), and a
  one-shot T1 reloads from the latch after it fires and counts on, as in a2picoMb.
- `CMakeLists.txt` mentions `test/ssi263_mock.c` and `test/usb_dev_selftest.c`, which aren't in
  the repository; they are only used when present, so the build doesn't need them.

## Releases and verifying downloads

Releases are numbered after the a2picoMb version they are built on, plus a data port revision:
`2026-12-11-dp1` is the first built on a2picoMb 2026-12-11. Each release contains:

- `a2picoMb-USB-DEV-DP_<release>.uf2`, built by this repository's release workflow from the tagged commit;
- `SHA256SUMS`, its checksum: check it with `sha256sum -c SHA256SUMS`;
- `THIRD_PARTY_NOTICES.md` and `NOTICE-newlib.txt`, the licenses of the code in the firmware.

Releases are immutable once published, and GitHub records a build attestation for the `.uf2`. To check
that a download was built by this repository's workflow: `gh attestation verify
a2picoMb-USB-DEV-DP_<release>.uf2 --repo arguingbananas/a2picoMb-dataport`. Upstream fixes, security ones
included, reach users only through a new release here.

## Credits and license

MIT, like a2picoMb (see `LICENSE`, which keeps a2picoMb's copyright lines). Built on:

- [a2picoMb](https://github.com/shunkita/a2picoMb) by Shunichi Kitahara (MIT), the whole Mockingboard
  firmware, which in turn uses [ayumi](https://github.com/true-grue/ayumi) by Peter Sovietov for the
  AY-3-8910s and Robert Elmer's SSI-263 speech code (both MIT; notices in the source files);
- [a2pico](https://github.com/oliverschmidt/a2pico) by Oliver Schmidt (MIT), the bus library, and the
  [Pico SDK](https://github.com/raspberrypi/pico-sdk) (BSD-3-Clause), with TinyUSB and BTstack as
  that SDK provides them (BTstack is used by the Bluetooth variant only; see its own license);
- [a2pico-dataport](https://github.com/arguingbananas/a2pico-dataport) (MIT), the stand-alone
  data port this one grew from; its tools and players are now in `tools/`;
- [Monocypher](https://monocypher.org) by Loup Vaillant (BSD-2-Clause or CC0-1.0), which checks the
  signature of an update over Wi-Fi, in builds with `A2PICOMB_OTA` only.

The hardware PHI0 cycle counter (a PIO state machine with a DMA mirror) and the DMA window (a PIO state
machine that hands each read's address to a DMA chain) are ideas from
[mockingboard-pico](https://github.com/kue-m/mockingboard-pico) by kue-m (MIT); the code here is a new
implementation for the A2Pico2.

The crash report is an idea from [MegaFlash](https://github.com/ThomasFok/MegaFlash) (MIT); the code is new.

`THIRD_PARTY_NOTICES.md` has the full license texts of everything in the firmware.

## Trademarks

This project is not affiliated with, endorsed or sponsored by Apple Inc., Raspberry Pi Ltd, or the
authors of a2picoMb or the A2Pico. Apple and Apple II are trademarks of Apple Inc. Raspberry Pi and
Pico are trademarks of Raspberry Pi Ltd. Mockingboard was a product of Sweet Micro Systems. Other names belong to their owners and are used
only to say what this project works with.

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
