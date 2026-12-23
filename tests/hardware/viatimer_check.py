"""viatimer_check.py: are the card's VIA timers cycle-exact, as the 6522 datasheet gives them?

Runs viatimer.bin on the Apple II (make -C tests/hardware SLOT=n viatimer.bin) and compares every
sample with the datasheet: a timer started (T1C-H / T2C-H written) in cycle W with latch N reads N in
W+1, ..., 0 in W+N+1, $FFFF in W+N+2 (the time-out: the interrupt flag is set), then T1 reloads and
reads N again (a time-out every N + 2 cycles) while T2 counts on down ($FFFE, ...). The last test
starts T1 with a read-modify-write (INC T1C-H), whose two writes come in back-to-back cycles. One
more sample checks that a T1L-H write doesn't re-arm a one-shot T1 that has fired.

With --irq the timers' interrupts are enabled on the VIA (the 6502 ignores them: SEI), so the card
also works out and drives /IRQ in the cycle of each time-out, when its answers come latest.

  python3 PATH/tests/hardware/viatimer_check.py --port /dev/ttyS0 [--repeat 5] [--irq]    (from an a2kit checkout)
"""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.getcwd(), "tools"))
import send  # noqa: E402

CODE, RES = 0x6000, 0x5000
N = 20
NS = 46
OFFSETS = [4] + list(range(6, 51))          # read cycle after the start, for k = 0, 2, 3, ... 46


def t1(j):
    if j <= N + 1:
        return N + 1 - j
    r = (j - (N + 2)) % (N + 2)
    return 0xFFFF if r == 0 else N + 1 - r


def t2(j):
    return (N + 1 - j) & 0xFFFF


# (name, expected byte for offset j, mask of the bits compared)
TESTS = [
    ("T1 free-run T1C-L", lambda j: t1(j) & 0xFF, 0xFF),
    ("T1 free-run T1C-H", lambda j: t1(j) >> 8, 0xFF),
    ("T1 free-run IFR6", lambda j: 0x40 if j >= N + 2 else 0, 0xC0),
    ("T1 one-shot IFR6", lambda j: 0x40 if j >= N + 2 else 0, 0xC0),
    ("T2 T2C-L", lambda j: t2(j) & 0xFF, 0xFF),
    ("T2 T2C-H", lambda j: t2(j) >> 8, 0xFF),
    ("T2 IFR5", lambda j: 0x20 if j >= N + 2 else 0, 0xA0),
    # INC T1C-H: its last write (1) starts T1 with latch $0100 + N, so it reads $0114 + 1 - j
    ("T1C-L after INC T1C-H", lambda j: (0x0100 + N + 1 - j) & 0xFF, 0xFF),
]


def with_irq(want, flag):
    """The IFR samples with IER = $60: bit 7 too, with the flag (in the T2 test it is always set: T1's
    flag, from the one-shot test before it, stays)."""
    return lambda j: want(j) | (0x80 if want(j) or flag == 0x20 else 0)


def one_run(s, port, irq):
    s.send_blob(bytes(NS * len(TESTS) + 1), RES)
    code = open(os.path.join(HERE, "viatimer.bin"), "rb").read()
    if irq:
        ier_off = b"\x78\xa9\x7f\x8d"             # SEI, LDA #$7F, STA IER
        assert code.count(ier_off) == 1
        code = code.replace(ier_off, b"\x78\xa9\xe0\x8d")
    s.send_blob(code, CODE)
    s.finish(CODE)
    return send.read_memory(port, RES, NS * len(TESTS) + 1, 5)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", required=True, help="a2kit receiver's serial port")
    ap.add_argument("--repeat", type=int, default=5)
    ap.add_argument("--show", action="store_true", help="print every sample of the first run")
    ap.add_argument("--irq", action="store_true", help="with the timers' interrupts enabled on the VIA")
    a = ap.parse_args()
    tests = [(n, with_irq(w, m & 0x60) if a.irq and "IFR" in n else w, m) for n, w, m in TESTS]
    port = send.open_port(a.port, 115200)
    s = send.Sender(port, retries=5)
    bad_runs = 0
    for r in range(a.repeat):
        raw = one_run(s, port, a.irq)
        wrong = []
        for t, (name, want, mask) in enumerate(tests):
            for i, j in enumerate(OFFSETS):
                got = raw[t * NS + i]
                if (got & mask) != want(j):
                    wrong.append("%s at W+%d: got $%02X, want $%02X" % (name, j, got & mask, want(j)))
            if a.show and r == 0:
                print("%-18s %s" % (name, " ".join("%02X" % (raw[t * NS + i] & mask) for i in range(NS))))
        rearm = raw[NS * len(TESTS)] & 0x40         # a fired one-shot T1 after a T1L-H write
        if rearm:
            wrong.append("one-shot T1 after a T1L-H write: IFR6 set again (got $%02X, want $00)" % rearm)
        bad_runs += 1 if wrong else 0
        print("run %2d: %d samples, %d differ from the datasheet" % (r + 1, NS * len(TESTS) + 1, len(wrong)))
        for w in wrong[:20]:
            print("    " + w)
    if a.irq:
        one_run(s, port, False)                     # leaves the interrupts off
    print("PASS" if bad_runs == 0 else "FAIL: %d of %d runs differ" % (bad_runs, a.repeat))
    sys.exit(1 if bad_runs else 0)


if __name__ == "__main__":
    main()
