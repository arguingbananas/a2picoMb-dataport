# Tests

Four kinds, from quickest to the real thing. The first two run anywhere and in CI
(`.github/workflows/ci.yml`); the last two need the card in an Apple II.

## 1. Host unit tests: `tests/host`

```
make -C tests/host
```

The Core 1 bus model (`mb_core`: the two 6522 VIAs and the AY register protocol) compiled for
the host and driven the way the Apple II drives it, through `mb_core_bus_read()` and
`mb_core_bus_write()`, with the PHI0 cycle count (`mb_host_cycles`, which `mb_cycles()` returns on
the host) advanced a cycle at a time and Core 1's work between accesses (`mb_core_tick_all()`) run
after each. Covers reset state, ports and DDRs, register read-back, IER/IFR and the IRQ line,
Timer 1 and Timer 2 cycle by cycle against the datasheet (N ... 0, `$FFFF`, then N again every
N + 2 cycles; one-shot, free-run, the full `$FFFF` range, a new latch taking effect at the next
reload, reads and flag clears in the very cycle of a time-out, catching up after Core 1 was busy
for many periods, the count wrapping at 2^32), and AY latch/write/read/reset with each register's
bit mask, both chips, the SSI-263 speech chip (phoneme timing, its request on CA1, power-down, the write queue,
and that every phoneme makes bounded sound), and the non-blocking audio queue. Core 0's audio synthesis (`ay_audio.c`) is stubbed out; the
stand-in in `stubs.c` records the sample each AY write is applied at, for the write-timing tests
(section 5).

On the card the cycle count comes from hardware (`infra/phi0`: a PIO state machine counts PHI0 and
DMA mirrors the count into RAM), and the timers are worked out from it rather than counted down.

Failures fail the run. Documented differences from the 6522 datasheet would be listed as
`KNOWN DIFFERENCE` without failing; there are none now.

### Replay: recorded music against known good output: `tests/host/test_replay.c`

Run by `make -C tests/host` with the others. Recorded Mockingboard music goes through the firmware's
own sound code, and the audio must come out exactly as the known good result says, so a change that
subtly alters how real tunes sound (a register mask, the envelope, noise, the timing of writes) fails
even where every unit test still passes.

- **The recordings** (`tests/replay/*.mbw`): AY register writes with the 6502 cycle each was made in,
  made by `tests/replay/make_recordings.py` (all original): `tune`, a tune written note by note on
  both chips (13.5 s); `groove`, a 60 Hz frame player as most Mockingboard music uses, with vibrato, a
  hardware-envelope bass in four shapes, noise drums with one-shot envelopes, a sweep through every
  noise period and a kick drum down to tone period `$800` (8 s); `samples`, sample playback through
  the volume registers every 128 cycles, with an AY reset in the middle (1.8 s).
- **The replay** makes the Apple II's bus writes for each (the six VIA stores of the Mockingboard
  protocol), hands them to `mb_core_bus_write()` at their cycle and time, and renders the sound with
  `mb_core_produce_pcm()`: the VIA, the AY protocol, the timed write queue and its timeline,
  `ay_audio.c` and ayumi, with only the USB resampler and Bluetooth's SBC encoder left out. Each
  recording is rendered three ways: `usb` (a 64-sample block every 1.45 ms), `usb-jitter` (blocks up to
  0.8 ms late, and a 30 ms stall with a catch-up burst every 300 blocks) and `bt` (seven 128-sample
  frames begun together every 20.3 ms, up to 2 ms late).
- **Known good** (`tests/replay/golden/`): for each recording and schedule, a CRC-32 of the whole
  44.1 kHz output and, every 4,096 samples (93 ms), a CRC-32 and each channel's RMS level. A
  difference fails, and the test says where the output first differs and how much the level changed;
  `tests/host/test_replay --wav DIR tests/replay` writes the output to listen to. A result that is
  mostly silent fails too, and is never written as known good.
- **A change meant to change the sound** (a synthesis fix, say) writes new known good files with
  `tests/host/test_replay --update tests/replay`, says why in its commit, and checks them on the card
  with `replay_check.py` (section 3).

The output is compared bit for bit, so the replay is built with `-ffp-contract=off` (no fused
multiply-adds). It is exact with GCC on x86-64 (CI), at `-O1` to `-O3` and under the sanitizers;
another compiler or CPU may differ in the last bit of a sample here and there, and would fail.

How well it catches what it is for, 17 Dec 2026: ten small faults put into `mb_core` and `ay_audio.c`
one at a time (a sample's length on the write timeline off by 1/256 us, the render margin 2.5 ms
instead of 2, the timeline's slew 1/16 instead of 1/32, the noise period cut to 4 bits, envelope
shape `$C` played as `$8`, a rewrite of R13 with the same shape ignored, the AY reset through ORB
lost, the register latch cut to 3 bits, the volume to its top 3 bits, the tone period to 11 bits): every one
failed, each in the recordings that use what it breaks.

### Coverage gate: `tests/host/coverage.py`

```
make -C tests/host coverage                                          # build for gcov, run, check
python3 tests/host/coverage.py tests/host/build-coverage --missing   # and list the lines no test ran
```

Builds the host test programs again with GCC's coverage counters, adds up which lines of the
firmware's sources they ran between them, and fails if any file has more lines left out than
`coverage-floors.txt` allows or isn't listed there, or if a source file isn't in any test program. So new code in
`mb_core` or `dataport` that no test runs fails CI, and so does a test that is dropped. The floors count lines left out, not a
percentage, so a big file gives no room to hide new ones. After adding tests, lower the floors with
`--update`; raising one needs a reason in the commit.

It says which lines ran, not whether a test would notice them going wrong (the replay's planted
faults above are for that), and it covers only the files the host tests compile: `board.c`,
`dp_window.c` and `infra/`, all but `wifi_config.c`, need the card. The largest part left out is `ay_audio.c`'s statistics, which only
diagnostic builds read.

## 2. Core 1 read latency: `tests/timing/read_latency.py`

```
pip install -r tests/timing/requirements.txt
python3 tests/timing/read_latency.py build/a2picoMb-USB-DEV_<version>.elf
```

The Apple II gives a card about 350 ns from the select edge to drive read data (79 cycles
at 225 MHz). On Core 1, `board()` polls the PIO address FIFO and, while it waits, does the
work that has fallen due (a timer time-out, the IRQ line, the SSI-263 strobe) in small pieces,
looking at the FIFO between each, so a read that arrives just after a piece has started waits for
that piece. The timers need nothing on the cycles in between: they are worked out from the PHI0
cycle count.

The test loads the **built ELF** into Unicorn (an emulated Cortex-M33), emulates the PIO0 and SIO
registers `board()` uses, runs `board()` to its idle loop, and then, for each timer situation
(nothing due, Timer 2 or Timer 1 timing out, free-run with IRQ enabled, all four at once), drops a
read into the address FIFO 0, 1, 2 ... cycles after the time-out fell due, measuring the cycles
until the data is pushed to the read state machine. It does this for a `$Cn02` read and for the
timer registers (`$Cn04`, `$Cn05`, `$Cn08`, `$Cn0D`), which work out the count and allow for a
time-out in their own cycle.

**Pass/fail:** no read's worst case may exceed `--limit` (default 96): the slowest read of release
2026-12-11-dp2 by the same model (its IFR read), which ticked the timers on every cycle and runs
fine on the Apple II. Comparing with a release measured the same way holds whatever the cost
model's calibration. Each read must also stay within `--slack` cycles (default 4) of its entry in
the script's `BASELINE` table (the worst cases below), so a change that makes a read slower fails
even while it is under the limit; a change meant to cost cycles updates the table and says why.
Cycle counts come from a simple Cortex-M33 model (loads 2, stores 1, taken
branches +1, push/pop 1 + registers, peripheral reads as loads); they compare builds fairly but are
estimates, so the absolute 79-cycle budget is reported and only fails with `--strict`. `--trace`
prints the worst cases instruction by instruction.

In a data port build it also measures the data port's reads (the `$C0nE` stream, the `$C800`
window, the `$Cn10` ID, `$C0n2` and `$C0nA`) under every timer situation, with the same limit,
and reports how each compares with the slowest Mockingboard read.
In a build with `A2PICOMB_DMA_WINDOW` the `$C800-$CBFF` window is answered by DMA, not Core 1: the
test checks that Core 1 answers no `$C800` read, and measures the window row at `$CC00`, which Core 1
still serves (`dpwindow_check.py` measures the DMA path on the Apple II).

Worst cases by this model, release 2026-12-11-dp2 (per-cycle tick) and with the cycle counter:

| Read | dp2 | cycle counter |
|---|---|---|
| `$Cn02` (any VIA register but the timers) | 88 | 69 |
| `$Cn04` T1C-L / `$Cn05` T1C-H | 91 / 89 | 89 / 86; 92 / 89 with T1 a period overdue |
| `$Cn08` T2C-L | 92 | 78 |
| `$Cn0D` IFR | 96 | 96 |
| data port reads | 85-91 | 70-73 |

The RP2350's GPIO coprocessor instructions (`mcrr p0, ...`, used by `gpio_set_dir()`), which
Unicorn doesn't have, are replaced by one-cycle `nop.w` at load.

The "T1 a period overdue" state (latch 2, Core 1 more than a period behind) takes the rare path of
the T1 count; two or more periods behind also needs a division (about 10 cycles more), which only
a latch of a few cycles or a stall of Core 1 can cause, and isn't measured.

**The Wi-Fi build** has its own limit (108) and `WIFI_BASELINE`, and the test also times every piece of
beginning and ending a network upload (`dp_net_req`). This model has no other traffic on the memory
buses, and that is what matters there: see "Under Wi-Fi traffic" in section 3.

### Core 1's bus loop stays out of flash: `tests/timing/ram_check.py`

```
python3 tests/timing/ram_check.py build/a2picoMb-USB-DEV_<version>.elf [--list]
```

What answers the Apple II must be in RAM: a flash cache miss can make a read late, and while Core 0
saves the Wi-Fi network flash can't be read at all. A `static` function or a `const` table added to the
loop lands in flash unless it is marked, and works nearly always. This follows every branch, call,
jump table and table of functions from `board()` in the built ELF, and fails if anything the loop runs,
or a table or constant it uses, is in flash, or if it meets a jump it can't follow or code it never came
to. What `board()` does once before its loop may be in flash. It guards against the usual slips and is no
proof: it doesn't see addresses worked out or stored while running, nor interrupt handlers, and it can
object to something harmless (the script's first comment has the list). CI runs it on every build, after `test_ram_check.py`, which tries it on
small programs that each reach flash in a way of their own. The idea is
from [MegaFlash](https://github.com/ThomasFok/MegaFlash)'s `check_bus_ram.py`; the code is new.

### The PIO programs and DMA, simulated: `tests/pio/test_pio.py`

```
pip install -r tests/timing/requirements.txt
python3 tests/pio/test_pio.py build/a2picoMb-USB-DEV_<version>.elf
```

Tests this repository's own PIO programs (the PHI0 cycle counter and, in a build with
`A2PICOMB_DMA_WINDOW`, the `$C800` window) with no card. It loads the **built ELF** into Unicorn, runs
the firmware's own setup and Core 1's bus loop, and connects the state machines and DMA channels they
configure to a small simulator (`piosim.py`) with an Apple II making bus accesses on the pins. So it
tests the programs, pins and settings that ship, not a copy.

- **PHI0 counter:** counts every cycle once, also when PHI0 rings on both edges.
- **Window:** every byte of a block, every block of the ring, the first read after a move to the next
  block, nothing driven outside `$C800-$CBFF` or on writes, and `$CFFF` giving the window up.
- **`/RESET`:** a pulse before every single instruction of Core 1's handling of each access that moves
  the window; `$C800` must never be answered afterwards. This is the race that can't be set off on an
  Apple II: with `dpw_set`'s two writes in the other order, it fails.
- **A board without ENBL:** Core 1 alone answers the window.

It takes about a minute in a DMA window build and a second or two in the others. It can't show
electrical timing (the DMA's latency in it is nominal; `dpwindow_check.py` measures the margin),
the a2pico library's state machines, or anything that needs Core 1 and the PIO to run in the same
instant: the state machines stand still while Core 1's code runs. A PIO or DMA feature the
simulator doesn't know raises an error rather than passing.

## 3. On a real Apple II: `tests/hardware`

6502 programs, run through an [a2kit](https://github.com/arguingbananas/a2kit) receiver over a
Super Serial Card. `make -C tests/hardware SLOT=n` assembles them (cc65).

- **`mbstress.s` + `stress_run.py`**: 256 passes per run of writing pseudo-random values to AY
  registers 0-13 on both chips and the VIAs' T1 latches, and reading every one back. The runner
  repeats it (by default once a minute), logs every mismatch with chip, register, value written
  and read, optionally compares the ROM every N rounds, and stops (with a grabber screenshot if
  one is attached) if the receiver stops answering.
- **`mbexp.s` + `timer_load_run.py`**: 131,072 reads per run of a register that must read `$FF`,
  under three Timer 1 loads (quiet, free-run every 257 cycles, free-run every 3 cycles),
  interleaved. A read the card misses shows the Apple II's floating bus (`$A0`, `$00`, a screen
  character): this is how the read-deadline misses were first measured.

- **`viatimer.s` + `viatimer_check.py`**: are the VIA timers cycle-exact? Starts T1 (free-run and
  one-shot) and T2 with a latch of 20 and reads T1C-L, T1C-H, T2C-L, T2C-H or IFR at every cycle 4
  to 50 after the start (through the time-out at 22, the reload and T1's next time-out at 44), and
  compares the samples with the 6522 datasheet. 13 Dec 2026: 25 runs, all exact (with and
  without audio streaming); with the timer code of release 2026-12-11-dp2, 33 of 322 differ (T1
  reloads a cycle early, IFR is set a cycle late). An eighth test starts T1 with `INC T1C-H`, whose
  two writes come in back-to-back cycles, so the card must time the second by its own cycle (368
  samples in all): 20 runs exact on the USB data port and Bluetooth builds. One more sample checks
  that a T1L-H write doesn't re-arm a one-shot T1 that has fired (IFR6 stays clear).
- **`dpwindow.s` + `dpwindow_check.py`**: does the `$C800` window show the clip, and does the card
  let go of `$C800`? The card must hold a version 1 clip (`dpload.py`). The 6502 rewinds the clip,
  steps over the blank opening (the first run of 8 blocks that each differ from the one before;
  `--skip`), copies 8 window blocks to RAM (moving on with `$C0n0` and waiting for each), then
  releases the window, selects the Super Serial Card in slot 2 and copies its ROM from `$C800`; the
  host compares the blocks with the clip and the ROM with a dump of 341-0065 (two cards driving the
  bus would show there). It also reads one byte in the instruction straight after each `$C0n0`,
  after a claim and after selecting the SSC (the earliest the 6502 can), at an offset where the old
  block differs, so a window base or release that came late would show; and it checks that no move
  was an underrun. In a data port build with `-DA2PICOMB_PHI0_TESTREGS=ON` (and the DMA window, the
  default), `--delays` holds every DMA window read back by that many PIO clocks (a write to
  `$Cn94`), to measure the margin the DMA path leaves. 14 Dec 2026: exact up to 58 extra clocks (290 ns), wrong from 62, so the DMA
  path answers about 290 ns before the Apple II takes the byte, whatever Core 1 is doing; the SSC
  ROM read right in every run. 16 Dec: the same edge on blocks 26-33 (the 14 Dec runs used the clip's
  first, blank, frame), and every straight-after read right up to 58. The delay stays set until the
  next write or restart; the script sets it back to 0 after a sweep, also when one fails.
- **`phi0test.s` + `phi0_check.py`**: is the hardware PHI0 cycle counter exact? Needs a build with
  `-DA2PICOMB_PHI0_TESTREGS=ON` (the Apple II reads the count at `$Cn90-$Cn93`). The 6502 reads it
  around loops of known length; the differences must match the 6502's own cycle count exactly.

- **`replay.s` + `replay_check.py`**: does the card play the replay test's recordings the way its
  known good output says? The runner turns a recording (`tune`, `groove`; `samples` doesn't fit in
  memory this way) into a table of waits and writes that `replay.s` plays, each write within a few
  cycles of its recorded time on the Apple II's clock (the timing is checked cycle for cycle in py65
  with `--simulate`), records the card's USB audio, and compares it with `test_replay --wav`'s `usb`
  output: on each channel the level every 50 ms may differ by 6.5% on average (`--max-level`) and the
  third-octave spectrogram must correlate at least 0.95 (`--min-spec`). They can't match exactly: the
  AY's tone and noise generators run at a phase of their own on each, so two tones on one chip beat a
  little differently. 17 Dec 2026, II+, firmware with the DMA window: twice, level differences 0.4-0.8%
  (tune left), 5.4-5.5% (tune right, a bass and an arpeggio beating), 2.6% and 1.7% (groove),
  spectrograms 0.965-0.998, overall level card/host 0.99-1.01. A right channel 20 ms late gives 9-15%,
  or a spectrogram of 0.70 for the groove; a note in eight at half level gives 7-9%.

- **`livestream.s` + `livestream_check.py`** (Wi-Fi builds): does every byte of a live stream reach the
  6502, once and in order? Streams random bytes, up to 2 MB, and compares two check bytes the 6502 makes
  for each 256-byte page; `--pause` makes the 6502 slow, so the card has to hold the computer back, and
  `--break-at` cuts the connection; `--endless` streams without telling the length first. `viatimer_check.py --irq` enables the timers' interrupts on the
  VIA, the case in which the card has most to do in the cycle of a time-out.

- **`crash_check.py`**: does the card report its crashes (build options `A2PICOMB_CRASH_REPORT` and
  `A2PICOMB_CRASH_TEST`)? Crashes the firmware in five ways by a letter on the USB port; each must bring the
  card back with a report that names the right function. 24 Dec 2026, II+: all five; back in 0.4 s after a
  crash, 5.5-8.5 s after a hang, and the Apple II carried on.

### Under Wi-Fi traffic

On a II+ with an A2Pico2 Lite W, 22-23 Dec 2026. *Heavy*: 1,400-byte pings every 2 ms (700 KB/s each way) and
210 KB uploads back to back, far more than any real use. *Like a live stream*: such pings at 100 KB/s.
Runs of `viatimer_check.py` (369 samples) with a sample wrong, a read in the very cycle of a
time-out (once, 3 cycles later), answered too late:

| Core 1's code | heavy | heavy, `--irq` | like a live stream, `--irq` |
|---|---|---|---|
| as in the other builds | 13 of 60 | | |
| its data in a memory bank of its own (`MB_BUS_DATA`) | 6 of 60 | | |
| also the IRQ line raised in the same step as the time-out | 0 of 120 | 5 of 240 | 1 of 240 |
| the line raised first, in a step of its own (`mb_core_timeout_irq`) | 0 of 120 | 1 of 240 | 0 of 240 |
| the same, final build (main loop on its own stack) | 0 of 552 | 14 of 552 | 3 of 240 |

The last is what the build has: only the network's code differs from the row above, so how often it
happens also depends on how the code lies in memory, or on chance. Its heavy runs are from a 4-hour soak. Release 2026-12-11-dp3, without Wi-Fi: 0 of 240 with `--irq`. The bus
code of the builds without Wi-Fi is the same, byte for byte, as before the option was added. Not tested:
time-outs of both VIAs in the same cycle, under traffic.

Sound: without filling the sound buffer after every packet (`packet_then_sound` in `infra/net/wifi.c`),
heavy traffic broke it up (`ay_samples.py` 65%, `replay_check.py` failed). With it: 98% and both
recordings pass.

The main loop has a stack of its own (`wifi_run()`), and `dpwifi.py status --usb` shows the most of it
ever used: 3,584 of 8,192 bytes, after another device claimed the card's mDNS name while it joined.

Code run through the a2kit receiver must return with carry clear (`CLC`, `RTS`); with carry set
the receiver drops to the Monitor.

### What they found on a II+ (28 Nov 2026, firmware 2026-11-28, USB_DEVICE)

- `stress_run.py` overnight: 4,718,592 card writes in 576 rounds, 354 read-back mismatches in 259
  rounds, on both chips and every register. 252 of the 259 first mismatches of a round read back
  floating-bus values (`$A0`, `$00`, `$D4`, a character on screen); 7 read `$FF`.
- Reads of a register that must be `$FF`, 655,360 per condition, with Timer 1 on both VIAs:

  | Timer 1 | Reads that missed |
  |---|---|
  | one-shot, latch `$FFFF` (an underflow every 65,536 cycles) | 0 |
  | free-run, latch `$0100` (every 257 cycles) | 4,290 (1 in 152) |
  | free-run, latch `$0002` (every 3 cycles) | 215,421 (1 in 3) |

- `read_latency.py` on the same build: a timer event adds 24 to 176 cycles to a read's worst case.

## 4. USB-DEV stream open/close: `tests/hardware/usb_reopen.py`

```
pip install -r tests/hardware/requirements.txt
python3 tests/hardware/usb_reopen.py [--cycles 1000]
python3 PATH/tests/hardware/usb_reopen.py --port /dev/ttyS0     (from an a2kit checkout)
```

For the USB-DEV build, with the card's USB connected to a computer. Each cycle opens a capture
stream on the card, records half a second, and closes it: opening selects the streaming
interface (`SET_INTERFACE` alt 1) and closing deselects it (alt 0). That is the sequence that
crashed Core 0 in #13, where a second alt 1 found the isochronous IN packet still armed from the
first. Linux's `snd-usb-audio` does it a few times while it probes the card, so on Linux the card
died as soon as it was plugged in; a host that opens the stream only once never sees it.

Each cycle must open and deliver samples. With `--port`, the Apple II also plays `mbtone.s`
through an a2kit receiver (a steady 440.9 Hz tone on the left AY, 659.1 Hz on the right), and each
cycle must carry both tones on the right channels. Without `--port` the card only needs to be in a
powered slot. The test stops at the first failure; a card that has crashed no longer answers USB
control requests.

It uses PortAudio through `sounddevice`. On Linux, nothing else may hold the card's capture
device while it runs (PipeWire and PulseAudio let go of it when idle, but a loopback or a
recording keeps it open).

On a II+ (A2Pico2Lite W, Linux 7.0, firmware 2026-12-11): 1,000 cycles with `--port` in about
10 minutes, every one with both tones right, and no USB errors in the kernel log.
On firmware from before #14 (the same source at 7e51404) it fails before the first cycle, because
the kernel's probe has already crashed Core 0 by then (`usb_set_interface failed (-110)` in the
kernel log) and PortAudio can't open the card; the Apple II side still works. Put back on
2026-12-11 (BOOTSEL and an Apple II power cycle), the same run passes again.


## 5. AY sample playback: `tests/hardware/ay_samples.py`

```
pip install -r tests/hardware/requirements.txt
make -C tests/hardware SLOT=n
python3 PATH/tests/hardware/ay_samples.py --port /dev/ttyS0     (from an a2kit checkout)
```

For the USB-DEV builds; a2picoMb-dataport's addition, not upstream's. Mockingboard speech and drum players play samples through the AY volume
registers: with a channel's tone and noise off, its volume is its output level, so writing it a few
thousand times a second plays a recording. That only works if the card plays each write when it was
made. `aysample.s` turns tone and noise off on channel A of both chips and rewrites the volume every
128 cycles (7,972 times a second, a2kit's sound rate) from an 8-step sine: a 996.6 Hz tone for 4.1 s.
The runner records the card's USB audio meanwhile and checks, on each channel, that the strongest
frequency between 80 Hz and 4 kHz is the tone and that at least 80% of the sound in that band is
within 30 Hz of it. As with `usb_reopen.py`, nothing else may hold the capture device (unload a
PipeWire loopback and give PipeWire a few seconds to let go).

On a II+ (13 Dec 2026, USB-DEV-DP): the firmware with timed writes gives 996.6 Hz with 99.3% of the
sound in the tone on both channels. The 2026-12-11-dp1 release, which applied writes once per
1.45 ms audio block, gives 259 Hz and 287 Hz aliases with 1.3% and 1.6% in the tone (the new
firmware was run before and after it).

The host tests check the same thing without hardware (`test_ay_writes_timed` and the next two in
`tests/host/test_mb_core.c`): writes made every 125 us land 5-6 samples apart at a steady delay, even
with the audio and Pico clocks 0.1% apart, and reach the synthesizer at once when nothing renders.


## 6. This repository's additions: the data port, warnings, Python versions

These are a2picoMb-dataport's, not upstream a2picoMb's.

- **`tests/host/test_dataport.c`** (run by `make -C tests/host`, after the mb_core tests): the data
  port compiled for the host, with stand-ins for the a2pico library and Pico SDK headers
  (`tests/host/dp_stubs/`). It drives Core 1's register handlers (`dataport/dataport.h`) as the
  Apple II would and Core 0's `dp_task()` as the main loop would, taking turns in one thread:
  CRC-32 (whole and in 4 KB pieces), header checks, the version 1 decoder (every frame exact,
  looping; damaged, short and malformed clips refused without writing past the page), the `A2D3`
  ID, uploads (checked OK, damaged, too big), the `$C0nE` stream and its rewind, the `$C800`
  window serving every frame, underruns, and a new upload begun at the moments Core 0 publishes
  its verdict on the last one (`DP_TEST_HOOK`), which must not be lost. Also the programs on the card through `$Cn3F`, which
  must leave the clip where it was; `tools/sim_dpmenu.py` runs the loader and the menu against the same code, in every slot.
- **`tests/host/test_dp_net.c`, `test_wifi_config.c`** (run by `make -C tests/host`): the Wi-Fi build's
  protocol and data port side (uploads whole, in pieces, damaged and too big; a computer that goes away
  at any point; an upload by the 6502 at the same time; live streams with a fast and a slow reader,
  their end and their breaking off), and its settings (the USB commands and the record in flash). The
  mb_core tests also run a second time with that build's Core 1 steps (`test_mb_core_wifi`). The radio
  and lwIP themselves (`infra/net/wifi.c`) are only tested on the card. `test_dp_net.c` also sends commands as the
  Apple II does (`dataport/dp_cmd.c`), and `tools/sim_dpsetup.py` runs the setup program against that code.
- **`tests/host/test_ota.c`** (run by `make -C tests/host`): updates over Wi-Fi (`infra/ota/ota_update.c`) into a
  pretend flash, with Monocypher checking real signatures: one that goes well, every kind that must be refused
  (another key, a damaged signature, piece or length, an older version, too big, too often, while the Apple II uses the card), and
  breaking off anywhere, after which nothing can be started. The slots, the trial and the restart (`ota.c`) are only
  tested on the card. On 26 Dec 2026, on an A2Pico2 Lite W in a II+: three updates over Wi-Fi went on; another key, no
  signature, one wrong bit, cut off, older and equal were refused; a firmware that doesn't keep itself was
  replaced by the one before; Ctrl-Reset in the middle of writing (7 times) and the power switched off in the middle did no harm.
- **`tests/clips`** (`make -C tests/clips`): the clip formats of `tools/a2pc.py` and `tools/a2pd.py` on
  synthetic clips: round trips, the same version 1 clip through the card's own decoder
  (`dataport/clipdec.c`), damaged and short clips refused, and version 2's sync bytes and screen holes.
  The players' simulators and Apple II checks are described in `tools/README.md`.
- **`tests/host/test_replay.c`** (also run by `make -C tests/host`): recorded music through the sound
  code against known good output; see the replay section under 1.
- **Sanitizers:** CI also runs the host suites under AddressSanitizer and
  UndefinedBehaviorSanitizer:
  `make -C tests/host clean && make -C tests/host CFLAGS="-std=c11 -O1 -g -Wall -Wextra -Wno-unused-parameter -fsanitize=address,undefined -fno-sanitize-recover=all"`.
- **Compiler warnings:** CI builds every firmware variant with `CFLAGS="-Wall -Wextra
  -Wno-unused-parameter"` (CFLAGS, not `-DCMAKE_C_FLAGS`, which would replace the SDK's own flags;
  CMake reads it only when it first configures a build directory, so use a fresh one) and `tests/check_warnings.py BUILD.log` fails on any warning in this project's code that isn't
  in `tests/warnings-baseline.txt` (a2picoMb's existing ones).
- **Python:** the tools in `tests/timing` and `tests/hardware` need Python 3.12 or newer (numpy
  2.5 in `tests/hardware/requirements.txt` requires it; CI uses 3.12). `tests/check_warnings.py`
  needs only the standard library.
