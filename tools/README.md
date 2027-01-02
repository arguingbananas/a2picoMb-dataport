# Data port tools and players

Make a video clip, upload it to the card through the Apple II, and play it: full-screen hi-res
video at 10 frames a second, tear-free, with or without Mockingboard music. They need a card with the
`USB-DEV-DP` firmware (see the [main README](../README.md), which also lists the card's registers).

You also need:

- [a2kit](https://github.com/arguingbananas/a2kit): its receiver running on the Apple II, its Python
  environment, and a checkout to run these tools from (they import a2kit's own `tools/`);
- cc65, for the 6502 programs: `make -C tools SLOT=n` (5 by default);
- for the simulators, py65; for recording, ffmpeg and a USB video grabber on `/dev/video0` (Linux).

## What is in the slot

```bash
python3 PATH/tools/dpinfo.py --port /dev/ttyS0          # slot, firmware version, clip size, Wi-Fi or not
python3 PATH/tools/dpinfo.py --port /dev/ttyS0 --show   # ... and on the Apple II's screen, until a key is pressed
```

It looks for the card in every slot. `dpinfo.bin` also runs without the computer: load it at `$6000` and
`CALL 24576`. Simulator: `python3 tools/sim_dpinfo.py`.

## Playing a clip

From an a2kit checkout, with `PATH` this repository's folder, the card in slot 5 and the receiver
running:

```bash
python3 PATH/tools/gif2clip.py clip.gif clip.a2pc --raw clip.bin   # convert (GIF or folder of frames)
python3 PATH/tools/dpload.py --port /dev/ttyS0 clip.a2pc           # upload: ~50 s for 210 KB
python3 PATH/tools/dpplay2_run.py --port /dev/ttyS0 --clip clip.bin
```

The demo clip is a2kit's `hello_apple.gif` with the title A2PICO and its birds redrawn as seagulls:
`python3 PATH/demo/make_gulls.py hello_gulls.gif`.

A clip stays in the card's RAM until power-off, up to 320 KB. Uploads go through the Apple II, so the
card never leaves the slot: the host sends 32 KB at a time into Apple RAM with a2kit's receiver
(checked packets) and `dpup.s` passes it to the card, which checks a CRC-32 before playing.

## Music video

The Mockingboard is on the same card, so the 6502 can play a clip and music together. The music
(`mvtrack.py`: an original I-vi-IV-V tune arranged for the demo's 319 frames) is a track of AY register
writes in Apple RAM, made after each flip, so it is locked to the picture. Two players:

- **`dpplaymv.s`, the card decodes:** the 6502 copies 8 KB a frame from the card's `$C800` window.
- **`dpplayd.s`, the Apple II decodes:** the card only serves the clip as a byte stream (`$C0nE`,
  rewound by `$C0nF`). `a2pd.py` codes each frame as the bytes that differ from frame k-2 (the hidden
  page holds it), as tokens the 6502 applies straight into the page. Frames are timed with the
  Mockingboard's VIA timer 2 (decoding takes 0.1-4.6 fields), and a guard stops the player before
  it can write outside the page: a run may not reach the end of the page, and each frame ends with a
  sync byte. After a lost or doubled byte the stream often falls back into step within the frame; the
  player then carries on with some wrong bytes in the picture until
  they are redrawn.

```bash
python3 PATH/tools/a2pd.py clip.bin clip.a2pd                # version 2 clip: the Apple II decodes it
python3 PATH/tools/dpload.py --port /dev/ttyS0 clip.a2pd     # (or clip.a2pc for dpplaymv)
python3 PATH/tools/dpplaymv_run.py --port /dev/ttyS0 --clip clip.bin --out DIR --player dpplayd
```

`dpplaymv_run.py` records the grabber and the card's USB audio (Linux, PipeWire) and muxes them into
`DIR/musicvideo.mkv`. PipeWire has been seen to drop a few milliseconds of sound every few seconds;
`--alsa hw:CARD=NAME` records straight from the card instead (`arecord -l` shows the name; unload any
PipeWire loopback of the card first). `mvcheck.py` checks the soundtrack's melody against the score.
`mvplay.py` plays once with `dpplayd` and checks the result, with no recording needed.

On a 1979 Apple II+ with an A2Pico2 Lite W in slot 5 (the gull clip, 319 frames, Dec 2026):

| | dpplaymv (card decodes) | dpplayd (Apple II decodes) |
|---|---|---|
| frame rate | 9.92 fps | 9.92 fps |
| last frame, tearing | exact, none | exact, none |
| melody notes on time | 102 of 102 | 102 of 102 |
| 6502 time left at 10 fps | ~12% | ~83% |
| clip / upload | 210 KB / 53 s | 282 KB / 70 s |
| a bad read | one wrong byte for a frame | the player stops, or plays on with some wrong bytes |

## Wi-Fi

With the `USB-DEV-DP-WIFI` firmware (experimental; the main README says how to build it and what to know
about its security). Choose the network once, in one of two ways. **On the Apple II**, with `dpsetup`, which needs no USB
cable:

```bash
python3 PATH/tools/dpsetup.py --port /dev/ttyS0      # then go on at the Apple II
```

It lists the networks the card hears; pick one and type its password. An Apple II+ has no small letters, so letters
are small unless you press ESC first, and capitals show in inverse; ESC and a digit gives the characters its keyboard
lacks. The password shows while you type and is wiped at RETURN. It never comes to the computer. Without a computer: load
`dpsetup.bin` at `$6000` and `CALL 24576`. Simulator: `python3 tools/sim_dpsetup.py` (needs a C compiler).

**Over the card's USB cable**, with `dpwifi.py`, which needs no Apple II and no a2kit, only pyserial for this step:

```bash
python3 PATH/tools/dpwifi.py set --usb /dev/ttyACM0 "My network"      # asks for the password
connected ip=192.168.1.23 host=a2pico-1234.local port=6502 ...
```

From then on the card joins that network at power-on, and again if it goes away. USB isn't needed for
that. Use the name or the address it printed:

```bash
python3 PATH/tools/dpwifi.py send --host a2pico-1234.local clip.a2pc   # then play it as above
python3 PATH/tools/dplive_run.py --port /dev/ttyS0 --host a2pico-1234.local clip.bin [more.bin ...]
python3 PATH/tools/dpav_run.py --port /dev/ttyS0 --host a2pico-1234.local clip.mp4      # with sound
python3 PATH/tools/dpmotion_run.py --port /dev/ttyS0 --host a2pico-1234.local clip.mp4  # fast motion, with sound
python3 PATH/tools/dpinput.py --port /dev/ttyS0 --host a2pico-1234.local        # steer a picture from the Apple II
python3 PATH/tools/dpwifi.py status --host a2pico-1234.local           # or --usb /dev/ttyACM0
python3 PATH/tools/dpwifi.py forget --usb /dev/ttyACM0                 # erase the network
```

- **`send`** puts a clip on the card in a fraction of a second; the card checks it as it does one uploaded
  by the Apple II. A clip that is playing is replaced: stop the player first. If the Apple II begins an
  upload of its own, that one wins.
- **`dplive.s`** shows raw hi-res pictures (`a2pc.py --raw`, `gif2clip.py --raw`) as they come in, 11.7 a
  second, for as long as the computer sends them (`--loop 0`: until you stop it). It flips without waiting for the vertical blank, so
  a moving edge can tear for one field.
- **`dpinput.py`** sends pictures that the Apple II steers: a square to move with I J K M, the arrows or (`--joystick`) a joystick, and the keys
  typed; ESC ends it. `dplive` passes the keys and the joystick to the card (`$C0n4`-`$C0n7`, `dataport/dp_input.h`), which sends them to
  the computer along with how far the 6502 has read, so that each picture can be drawn just before it is needed: (time still to be measured) from a key
  to its picture. Its `Steer` class is for programs of your own. Only what a program writes to those addresses is sent, and only
  to a computer that is sending it pictures.
- **`dpav.s`** plays pictures with sound: `dpav_run.py` turns a video (and its sound, or a `--wav`) into one
  stream of 7.49 whole hi-res pictures and 6,239 samples a second. The 6502 copies the pictures and writes
  the samples to the Mockingboard's volume registers, each step timed to the cycle: a picture lasts
  exactly 8 screen fields, so none tears (on a 60 Hz machine). A sample is the sum
  of two levels, on two channels of the first sound chip: in stereo it comes from the left.
- **`dpmotion.s`** plays fast motion with sound: `dpmotion_run.py` sends only the bytes that changed, so a
  picture takes as long as its changes do: 58 a second for simple animation, 23 for a zoom of the whole
  screen (60 and 41 with `--silent`), with 4,906 samples a second as in `dpav`. The computer lays out every
  operation of the 6502 in time (`dpmotionlib.py`), so samples come evenly and nothing tears (on a 60 Hz
  machine). `--period 164` gives clearer sound and slower motion. It plays the first minute
  unless `--seconds` says more (about 1 GB of the computer's memory a minute). Every operation in the stream is
  checked before it is used, so a bad stream can stop the player but not write anywhere else.
- **`stream`** feeds any file to `$C0nE` for a player of your own; with `-` it passes on what another program
  writes, as it comes, until that program ends (`camera-program | dpwifi.py stream --host NAME -`). The card keeps up to 316 KB ahead and
  makes the computer wait when that is full. Read `$C0n7`, then up to that many 256-byte pages from
  `$C0nE`, and look again. When it gives 0, `$C0nA` tells why: 7, wait for more; 8, the end (look at `$C0n7`
  once more: the last pages can arrive in between); 4, broken off. A last page that isn't full is filled up
  with zeros. The protocol is in `dataport/dp_net.h`.
- **`sign`** and **`update`** put a new firmware on a card built for that: see "Updates over Wi-Fi" in the main README.
- If it doesn't connect, `dpsetup` says why, or `status --usb` shows `err`: -2 no such network, -3 wrong password. The card tries
  again by itself, and while it does, or is told a new network, the sound can stop for a moment.

## How `dpplay2` plays without tearing

The 6502 copies each frame into the hidden hi-res page, puts `$9B` back into that page's screen holes,
waits for the start of the vertical blank the way a2kit's video player does on a II+ (the floating bus
shows hole bytes only in the top third of the screen and the blank), then flips. Copying from the card
runs at 97 KB/s (12.1 full screens a second; the serial line carries 11.5 KB/s).

Measured on the same II+ on 29 Nov 2026, with the stand-alone data port firmware this one grew from:
every one of 319 frames shown for exactly 6 fields, no underruns, and none of 935 grabber captures
more than 1% off a real frame.

## Clip formats

- **`.a2pc`, version 1** (`a2pc.py`): each frame as its XOR with the one before, run-length coded.
  The card decodes it. The demo: 2.5 MB of hi-res pages in 210 KB.
- **`.a2pd`, version 2** (`a2pd.py`): for the Apple II to decode, as above.

Both have the same header with a CRC-32; each script's opening comment has the details.

## Tests and checks

- `make -C tests/clips` (in CI): both formats' round trips, in Python and in the card's C decoder.
- In py65, against models of the card and the II+'s floating bus: `sim_dpup.py CLIP.a2pc` (the upload
  relay), `sim_dpplay2.py CLIP.bin`, `sim_dpplaymv.py CLIP.bin` and `sim_dpplayd.py CLIP.a2pd CLIP.bin`
  (the players; for the last two also the AY state after every frame. `CORRUPT=N` or `CORRUPT=+N` drops
  or doubles a stream byte to exercise `dpplayd`'s guard; `NOCLIP=1` gives the other two players a card
  with nothing to show, which they must give up on).
- `sim_dplive.py`, `sim_dpav.py` and `sim_dpmotion.py` (no arguments): `dplive`, `dpav` and `dpmotion` with fast, slow, late, short and broken
  streams; for the last two also every sample and the cycle it comes at.
- `sim_dpinput.py` (no arguments; needs a C compiler): `dpinput.py` against the card's own protocol code.
- On the Apple II: `dpplay2_run.py` checks underruns, vertical-blank give-ups and the last frame; with
  `--record` and `score_recording.py`, a USB video grabber scores every capture. `stream_probe.py
  CLIP.a2pd` reads the card's byte stream from the 6502 and compares it (slot 5 only).

## Ideas

Not planned work. The figures are estimates unless they say measured.

- Keeping clips in the card's flash so they survive power-off, faster uploads, and a2kit commands for
  the data port.
- **More over Wi-Fi.** The link is there (above); what could use it: compressed live pictures (`dplive`
  sends whole screens, and the 6502's copying is the limit), and
  a2kit's `narrate` with the picture or the speech from the card. Measured (19 December 2026, II+): the
  6502 read 40 KB/s from the stream while playing 6,378 speech samples a second, 0.2% of them late; with
  the speech on the serial line instead, 12.5 KB/s with 4% late. That was raw copying, without decoding
  or drawing.
- **Narrated video from the card, compressed.** a2kit's `narrate` streams speech and a picture over the
  serial line; with the picture in the card, the line is free for better speech. Measured on a
  158-second reading with a 947-frame animation (file sizes only, nothing run on the Apple II): the
  picture stream is 421 KB, 224-232 KB with an LZ scheme and 180 KB with zlib, which the card could
  unpack for the 6502. The speech is 504 KB, and 218 KB as a table of up to 256 short sample runs that
  the 6502 could look up. It would mostly make clips fit on the card (320 KB) and upload faster.

## History

The tools and players came from [a2pico-dataport](https://github.com/arguingbananas/a2pico-dataport),
the stand-alone data port firmware, along with their commits. That firmware claimed `$C800` on any
access to its slot page; this one only on `$Cn10-$Cn3F`, so a player must claim it there, as these do.
