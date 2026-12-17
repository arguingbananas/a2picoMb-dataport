"""dpwindow_check.py: does the $C800 window show the clip, and does the card let go of $C800?

Runs dpwindow.bin on the Apple II (make -C tests/hardware SLOT=n dpwindow.bin). The card must hold
a version 1 clip (dpload.py CLIP.a2pc); --frames is that clip as raw hi-res pages (8 KB each), from
which the window's blocks are known: block b is bytes b * 1024 ... of the file (8 blocks a frame).
The clip may start with blank frames, where every block looks the same and a stale block would
pass, so the program first steps over --skip blocks (default: up to the first run of --blocks
blocks that each differ from the one before).
Checks the window right after a rewind and after each move to the next block, then that the Super
Serial Card's ROM reads right at $C800 once the card has let go of it (--ssc-rom: a dump of 341-0065,
whose first 1 KB is $C800-$CBFF). Also checks single bytes read in the instruction straight after
each move, after a claim and after selecting the SSC: the earliest the 6502 can read, so Core 1's new
window base (or its release) must already be in.

With --delays (test builds with A2PICOMB_DMA_WINDOW and A2PICOMB_PHI0_TESTREGS) each window read
served by DMA is held back by that many PIO clocks (5 ns each), to find the margin the DMA path
leaves before the Apple II takes the byte.

  python3 PATH/tests/hardware/dpwindow_check.py --port /dev/ttyS0 --frames clip.bin \
      --ssc-rom 341-0065.bin [--repeat 3] [--delays 0,40,80,124]       (from an a2kit checkout)
"""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.getcwd(), "tools"))
import send  # noqa: E402

CODE, RES, PARAMS, BLOCKS, SSC = 0x6000, 0x5000, 0x5F00, 0x2000, 0x4000


def pick_offsets(want, nb):
    """For each block b >= 1, an offset (0-1023) where block b's byte differs from block b - 1's, so a
    read that still got the old block fails; then one for the claim (a non-zero byte of the last
    block). None where there is no such byte."""
    offs = []
    for b in range(1, nb):
        offs.append(next((o for o in range(1024) if want[b * 1024 + o] != want[(b - 1) * 1024 + o]), None))
    offs.append(next((o for o in range(1024) if want[(nb - 1) * 1024 + o]), None))
    return offs


def find_skip(frames, nb):
    """The first block from which nb blocks each differ from the one before (and the last has a
    non-zero byte), so every straight-after read can tell the blocks apart."""
    for skip in range(256):
        want = frames[skip * 1024:(skip + nb) * 1024]
        if len(want) < nb * 1024:
            break
        if None not in pick_offsets(want, nb) and (skip == 0 or want[:1024] != frames[(skip - 1) * 1024:skip * 1024]):
            return skip
    return None


def one_run(s, port, delay, nb, offs, skip=0):
    s.send_blob(bytes(16), RES)
    params = bytearray(0x31)
    params[0], params[1], params[2] = delay, nb, skip
    for i, o in [(b, offs[b - 1]) for b in range(1, nb)] + [(8, offs[-1])]:
        params[0x10 + i], params[0x28 + i] = (o or 0) & 0xFF, (o or 0) >> 8
    s.send_blob(bytes(params), PARAMS)
    s.send_blob(open(os.path.join(HERE, "dpwindow.bin"), "rb").read(), CODE)
    s.finish(CODE)
    res = send.read_memory(port, RES, 8, 5)
    if res[7] != 0xA5:
        raise IOError("dpwindow didn't finish")
    if res[1] != res[2]:
        raise IOError("%d underrun(s): a move to the next block didn't happen" % ((res[2] - res[1]) & 0xFF))
    first = send.read_memory(port, RES + 0x10, 10, 5)
    return res[0], send.read_memory(port, BLOCKS, nb * 1024, 5), send.read_memory(port, SSC, 1024, 5), first


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", required=True, help="a2kit receiver's serial port")
    ap.add_argument("--frames", required=True, help="the clip the card holds, as raw hi-res pages")
    ap.add_argument("--ssc-rom", required=True, help="a dump of the Super Serial Card's ROM (341-0065)")
    ap.add_argument("--blocks", type=int, default=8, help="window blocks to check (1-8)")
    ap.add_argument("--repeat", type=int, default=3)
    ap.add_argument("--skip", type=int, help="blocks to step over first (0-255; default: see above)")
    ap.add_argument("--delays", default="0", help="comma-separated PIO clocks to hold DMA reads back (0-124)")
    a = ap.parse_args()
    if not 1 <= a.blocks <= 8:
        sys.exit("--blocks must be 1-8 (dpwindow.s copies them to $2000-$3FFF)")
    delays = [int(d) for d in a.delays.split(",")]
    if any(not 0 <= d <= 124 for d in delays):
        sys.exit("--delays must be 0-124")
    frames = open(os.path.expanduser(a.frames), "rb").read()
    skip = a.skip if a.skip is not None else find_skip(frames, a.blocks)
    if skip is None or not 0 <= skip <= 255:
        sys.exit("--skip must be 0-255 (no run of %d differing blocks found in the first 256)" % a.blocks)
    want = frames[skip * 1024:(skip + a.blocks) * 1024]
    rom = open(os.path.expanduser(a.ssc_rom), "rb").read()[:1024]
    if len(want) < a.blocks * 1024 or len(rom) < 1024:
        sys.exit("--frames or --ssc-rom is too short")
    offs = pick_offsets(want, a.blocks)
    if None in offs:
        print("note: no telling byte for %d of the straight-after reads; those aren't checked" % offs.count(None))
    print("blocks %d-%d (after stepping over %d)" % (skip, skip + a.blocks - 1, skip))
    port = send.open_port(a.port, 115200)
    s = send.Sender(port, retries=5)
    failed = False
    try:
        for delay in delays:
            for r in range(a.repeat):
                status, got, ssc, first = one_run(s, port, delay, a.blocks, offs, skip)
                if status:
                    print("delay %3d run %d: a block never became ready" % (delay, r + 1))
                    failed = True
                    continue
                bad = [i for i in range(len(want)) if got[i] != want[i]]
                ssc_bad = sum(1 for i in range(1024) if ssc[i] != rom[i])
                line = "delay %3d (%4d ns) run %d: window %d of %d bytes differ" % (
                    delay, delay * 5, r + 1, len(bad), len(want))
                if bad:
                    line += " (first at block %d byte %d: got $%02X, want $%02X)" % (
                        bad[0] // 1024, bad[0] % 1024, got[bad[0]], want[bad[0]])
                line += "; SSC ROM at $C800: %s" % ("ok" if not ssc_bad else "%d bytes differ" % ssc_bad)
                early = []                  # reads straight after a move, the claim, the SSC select
                for b in range(1, a.blocks):
                    o = offs[b - 1]
                    if o is not None and first[b] != want[b * 1024 + o]:
                        early.append("block %d +%d got $%02X want $%02X" % (b, o, first[b], want[b * 1024 + o]))
                o = offs[-1]
                if o is not None and first[8] != want[(a.blocks - 1) * 1024 + o]:
                    early.append("claim got $%02X" % first[8])
                if first[9] != rom[0]:
                    early.append("SSC $C800 got $%02X want $%02X" % (first[9], rom[0]))
                line += "; straight after: %s" % ("ok" if not early else ", ".join(early))
                print(line)
                failed |= bool(bad) or bool(ssc_bad) or bool(early)
    finally:
        if delays != [0]:
            one_run(s, port, 0, 1, offs)    # the delay stays set on the card: back to 0, even after a failure
    print("FAIL" if failed else "PASS")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
