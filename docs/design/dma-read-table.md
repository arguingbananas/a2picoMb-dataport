# Design note: serving bus reads by DMA, without Core 1

Status: phase 1 built 14 Dec 2026 as the build option `A2PICOMB_DMA_WINDOW` (`dataport/dp_window.*`)
and tested on a II+; see [Results](#results-phase-1-14-dec-2026). On by default in data port builds
since 17 Dec 2026, after an overnight soak on the II+ (531 of 531 `dpplaymv` plays clean). Written
13 Dec 2026 against main e55409b.

## The idea (from kue-m/mockingboard-pico, MIT)

kue-m/mockingboard-pico answers Apple II reads without the CPU. A second address state machine
pushes `table base | address bits` for every read. One DMA channel copies that word into a second
channel's `read_addr_trig`. The second channel then copies one byte from the table into the read
state machine's TX FIFO, and the read state machine drives it onto D0-D7 (`firmware/src/mb_bus.pio`,
`mb_bus.c: table_read_dma_start`). The CPU still sees every access and handles what a read changes,
but only after the data is already on the bus. kue-m keeps the timer bytes in the table current by
running T1 and T2 as PIO counters, with one DMA channel per counter copying each count into the
table on every PHI0 cycle.

## Where our reads stand

Core 1 answers every read itself (`board.c`). `tests/timing/read_latency.py` estimates each read's
worst case from the select edge to the byte reaching the read state machine. The budget is
70 cycles at 200 MHz (about 350 ns), and the limit is 96, the slowest read of release dp2:

| Read | Worst case (cycles) | What decides the value |
|---|---|---|
| $Cn02 and the other fixed VIA registers | 44-69 | state Core 1 changes only on writes |
| $Cn08 T2C-L | 78 | worked out from the PHI0 count at the moment of the read |
| $Cn05 T1C-H | 89 | the same |
| $Cn04 T1C-L | 92 | the same |
| $Cn0D IFR | 96 | the same, plus time-outs Core 1 hasn't handled yet |
| $C800 window (data port) | 72 | `dp_cur[addr & 0x3FF]`, only while the card holds the window |
| $C0nE stream byte | 70 | next byte of the clip; the read moves the position on |
| $Cn10 ID, $C0n2, $C0nA | 70-73 | fixed or slowly changing |

Two things follow from this table.

1. **The table doesn't help the slowest reads.** The reads over budget are the timer counters and
   IFR, whose values change every cycle. A table can only serve them if PIO counters keep their
   bytes current, as kue-m does. That would replace the arithmetic timers from PR #9, which were
   checked exact against the 6522 datasheet on hardware (`viatimer_check.py`, 369 samples). It
   would also cost 4 state machines, 4 DMA channels and DMA traffic on every PHI0 cycle. **Not
   recommended.**
2. **The table does fit the data port window.** The window is the bulk traffic: 1 KB per block,
   read by the player every frame. Its bytes are fixed until the next `$C0n0` write moves to the
   next block. It is a 72-cycle read today, just over the budget, and reading it changes nothing.

## Proposal: phase 1, the window only

Serve `$C800-$CBFF` reads by DMA while the card holds the window. Everything else stays as it is.

### Pieces

- **The ring is the table.** `dp_ring` (64 blocks of 1 KB) gets `aligned(1024)`. The address for
  a window read is then `(dp_cur >> 10) << 10 | A0-A9`. No copying is needed: moving to the next
  block changes the base.
- **A window state machine on pio2.** pio2 has 3 free state machines and 28 free instruction slots
  (the PHI0 counter uses 1 and 4). Its in-pins are GPIO 2-13 (A0-A11), its jmp pin is GPIO 22
  (R/W), and it waits on ENBL (GPIO 26). On each access it:
  1. waits for ENBL to fall;
  2. leaves unless it is a read (`jmp pin`); on a read, samples A0-A9 into the ISR at once (`in pins,
     10`, shifting right), while the address is surely on the bus;
  3. leaves unless A11:A10 = 10 (copy the pins to OSR, discard 10 bits, take 2 into Y, test Y);
  4. takes the newest base Core 1 has pushed, emptying the TX FIFO down to the last entry. This is
     kue-m's `mb_t1` idiom (`pull noblock`, `mov x, osr`, then `mov y, status` with
     `STATUS_TX_LESSTHAN` until the FIFO is empty). X holds the base between reads;
  5. leaves if X = 0 (the card doesn't hold the window);
  6. `in x, 22`, which completes and autopushes `base << 10 | A0-A9` (the ISR shifts right, so
     the A0-A9 sampled in step 2 end up in the low 10 bits).

  The program (`dataport/dp_window.pio`) is 22 instructions. It takes the newest base on every
  select, not only on window reads, so the 4-entry FIFO can't fill: Core 1 sends a base only when
  it changes, and at most one per access.
- **Two DMA channels**, as in kue-m: channel A is paced by the window state machine's RX DREQ and
  writes to channel B's `al3_read_addr_trig`. Channel B moves 1 byte to `pio0->txf[SM_READ]`. The
  a2pico library's `read` program is unchanged: it already drives whatever arrives in its FIFO
  until ENBL rises.
- **Core 1 keeps the base current** by pushing to the window state machine's TX FIFO:
  - `dp_cur >> 10` when the card takes the window (a `$Cn10-$Cn3F` access) and whenever `dp_cur`
    changes while it holds the window (`$C0n0` next block, `$C0n1` rewind, upload begin);
  - 0 when it gives the window up (`$CFFF`), on Ctrl-Reset, and at start-up.
- **Core 1 stops answering window reads.** In this build `dp_window_read` does nothing for
  `$C800-$CBFF`; Core 1 still takes each address from the a2pico FIFO and drops it. Reads of
  `$CC00-$CFFE`, which show the same block again, stay with Core 1, as before.

### Rules that keep the bus safe

- **Exactly one source per read.** If both DMA and Core 1 pushed a byte for the same read, the
  extra byte would sit in the read FIFO. The read state machine would then drive it at once, in
  the middle of some other card's cycle, and serve the wrong byte on our next read. So the window
  state machine alone decides whether a window read is answered. Core 1 never pushes for
  `$C800-$CBFF`.
- **Never answer while the window is someone else's.** X = 0 is "not ours". The SSC in slot 2 has
  its own ROM at `$C800`, so a missed release would mean two cards driving the bus. Core 1 pushes
  0 as it handles `$CFFF`, a few hundred ns after the access. The Apple can't select another card
  and read `$C800` within that time (the next IOSEL is at least one 6502 cycle, about 980 ns,
  later). This should be confirmed on hardware (see Tests).
- **Ctrl-Reset.** The a2pico reset ISR stops pio0's state machines, but it doesn't know about
  pio2. Our `handler(true)` must also stop the window state machine and clear its X, or push 0.
  When /RESET rises, `pio_sm_init` re-initialises the read state machine and clears its FIFOs.
- **Bus priority.** `a2pico_init` gives Core 1 high bus priority (`BUSCTRL_BUS_PRIORITY_PROC1`).
  DMA reads of the ring could wait behind Core 1 if they hit the same SRAM bank. Measure first;
  if that happens, also give DMA high priority, or put the ring in a bank Core 1 doesn't use.

### Cost

1 state machine and 22 instruction slots on pio2, and 2 DMA channels. In use today: the PHI0
counter's 1, plus 2 for cyw43 in the Bluetooth build; the RP2350 has 16. 1 KB alignment can waste
up to 1 KB of RAM. Core 1's code shrinks a little.

### What it buys

- Window reads stop depending on what Core 1 happens to be doing. Today a window read can arrive
  just as Core 1 starts an idle-loop step and has to wait for it. The DMA path's latency should be
  tens of clocks (PIO synchronizer, push, two DMA transfers, pull). That is an estimate until
  measured.
- Core 1 gets a little more slack while the player reads, because the dropped addresses need no
  deadline.
- It does **not** change the Mockingboard reads, including the 96-cycle IFR read.

## Results (phase 1, 14 Dec 2026)

On the II+ (card in slot 5, Super Serial Card in slot 2), with `tests/hardware/dpwindow_check.py`
and a version 1 clip (`hello_gulls.a2pc`):

- **Margin.** A test build holds each DMA window read back by N PIO clocks (5 ns each). The window
  read exact up to N = 58 (290 ns) and went wrong from N = 62, in every run. So the DMA path
  answers about 290 ns before the Apple II takes the byte, and that doesn't depend on Core 1.
  (Open question 1: the absolute latency wasn't measured, only the margin, which is what matters.)
- **Content.** 8 blocks after a rewind and after each `$C0n0`, exact in every run. Those 14 Dec runs
  used the clip's first frame, which is blank, so they told the window from the floating bus but
  not one block from another. From 16 Dec the check steps over the blank opening (blocks 26-33) and
  also reads a byte in the instruction straight after each `$C0n0` and claim, at an offset where
  the old block differs: exact in every run, with the same 58/62 margin edge (open question 4: the
  base reaches the state machine in time, even for the earliest read the 6502 can make). The release check (the SSC's ROM at `$C800` after
  `$CFFF`) read right in every run, including the runs where the window itself was made too late.
- **Players.** v1 music video (`dpplaymv`, card decodes, window): 319 frames, 9.92 fps, last frame
  exact, the same as release dp2 (this player doesn't count late frames). v2 (`mvplay`, stream):
  319 frames, 0 late, last frame exact.
- **The rest.** mbtone ALL MATCH, viatimer 369 samples exact, phi0_check, ay_samples 99.3%, ping
  10/10. `read_latency.py`: the other reads unchanged.
- **Ctrl-Reset** (16 Dec), pressed 22 seconds into `dpplaymv`, which holds the window while it
  plays: the II+ went to Applesoft as usual. The first reads after the receiver was rebooted, with
  nothing having claimed the window again, found the SSC's ROM at `$C800` (5 of 5); the window
  check (5 runs), mbtone and a full play were right after that. The II+'s reset routine reads
  `$CFFF` itself, so this shows that the window is given up after a reset, not that the card's own
  reset path did it. (`tests/pio/test_pio.py` does show that, in simulation: the card's reset path
  alone gives the window up, whichever instruction of Core 1's the reset comes before.) An earlier
  press during the v2 player was also clean, but that player reads the `$C0nE` stream and never
  claims the window.
- **Soak** (16 Dec, 10 minutes each): 12 rounds of `dpplaymv` (window), each followed by the
  release check: 319 frames and the last frame exact every time. Before that, 11 rounds of the v2
  music video (stream, not the window) with uploads, soundtrack, mbtone and ping, all clean.
- **Overnight soak** (16-17 Dec, 9 hours, active cooling, cover off): 531 rounds of `dpplaymv`,
  each with the release check, and every 10th with an upload, the window check and mbtone. All 531
  clean: 319 frames, the last frame exact, all 102 soundtrack notes, and the music 30.93-30.96 s
  long (so no play more than one frame late). The sound was recorded straight from the card with
  `arecord`: PipeWire's capture dropped a few ms every 5 s that evening, which looked like a fault.

Open question 2 (both state machines sample the same address) holds: every block read exact.
Open question 3 (the A2Pico2 Lite without the radio): it has no ENBL, so after `a2pico_init()`
the firmware checks the board and, on that one, stops the state machine and lets Core 1 serve the
whole window as before (`dpw_check_board`). Not tried on such a board. The check costs Core 1's
remaining `$CC00-$CFFE` reads 6 cycles (78 by `read_latency.py`); players don't read there.

The margin was measured again after the state machine was changed to sample A0-A9 at the select
(the first version sampled them again just before the push, so the test delays also moved the
sample): the same edge, exact at +58, wrong from +62.

## Later phases (not proposed now)

- **Phase 2: fixed VIA registers and the ID bytes.** These are only 44-70 cycles today, so there
  is little to gain. Routing a scattered set of addresses in PIO is also awkward; a "served" flag
  would need its own lookup. Skip unless phase 1 turns out to be cheap and robust.
- **Phase 3: the `$C0nE` stream.** A DMA channel with read increment could hand out the next byte
  on each read. But the clip length isn't a power of two, so the wrap at `dp_slen` needs Core 1 to
  re-arm the channel, and that is a race if the Apple reads faster. Only worth it if Apple-side
  decoding needs more speed.
- **Timer counters in PIO (kue-m's model).** Rejected above.

## Open questions

1. How many ns does the DMA path actually take from ENBL falling to D0-D7 driven? Measure it with
   a test register: one build serves a fixed byte by DMA, the other by Core 1, and a 6502 loop
   checks both. A scope on D0 against ENBL would be better, if one is available.
2. Does the window state machine's sample of A0-A11 at ENBL's fall match the a2pico `addr`
   state machine's? Both wait on the same edge, so it should.
3. On the A2Pico2 Lite without the radio, the board has no ENBL line, only DEVSEL, IOSEL and IOSTRB
   on GPIO 26-28. There the state machine would wait on IOSTRB (GPIO 28) and need no A11 test. Do
   we support that board? The card here is a Lite W, which uses the ENBL programs.
4. The latest base must reach the state machine before the next window read. `$C0n0` followed by
   `LDA $C800,X` is at least 4 µs, and Core 1 pushes within about 1 µs. Confirm it with a player
   that advances and reads back to back.

## Tests (when built)

- Host: nothing new in `mb_core`. `read_latency.py` can't model DMA. It should drop the window row
  for this build and show that the other reads are unchanged.
- Hardware:
  - `dpload` + `mvplay` (319 frames, 0 late, last frame exact), and an mvplay soak.
  - A 6502 window-content check against the uploaded clip, including right after `$C0n0` and
    `$C0n1`.
  - **Release check:** give up the window with `$CFFF`, select the SSC (`$C200`), then read its
    `$C800` ROM and compare it with the dump of 341-0065. Two cards driving the bus would show here.
  - Ctrl-Reset in the middle of playback with a player that holds the window (`dpplaymv`), then
    the release check again.
  - The usual set: ping, mbtone, viatimer, ay_samples.
  - The Bluetooth build: does cyw43 still find its PIO state machine and DMA channels?

## Considered and skipped: AY writes stamped in 6502 cycles

kue-m stamps AY register writes with the PHI0 cycle count. We already stamp each write with
`time_us_32()` when Core 1 queues it, a fixed amount under 1 µs after the write cycle. The audio
timeline then maps real time to output samples. Against a 22.7 µs sample at 44.1 kHz, cycle stamps
would change nothing audible. They would also need a cycles-to-samples rate: the Apple averages
about 1,020,484 Hz, with a long cycle once per scan line. Stamps help kue-m only because their
design has no real-time stamp taken near the bus. Skipped 13 Dec 2026 (step 3 of the kue-m list).
