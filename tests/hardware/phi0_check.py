"""phi0_check.py: is the card's hardware PHI0 cycle counter exact?

Runs phi0test.bin on the Apple II (make -C tests/hardware SLOT=n; firmware built with
-DA2PICOMB_PHI0_TESTREGS=ON). The 6502 reads the counter before and after loops of exactly known
length; the difference between two measurements must equal the loop cycles between them, with no
error. Repeats the whole test, and reports any difference.

  python3 PATH/tests/hardware/phi0_check.py --port /dev/ttyS0 [--repeat 20]    (from an a2kit checkout)
"""
import argparse
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.getcwd(), "tools"))
import send  # noqa: E402

CODE, RES = 0x6000, 0x6200
PASS_CYCLES = 1286                    # one pass of the 6502 loop
M = (1, 2, 4, 16, 64)


def one_run(s, port):
    s.send_blob(bytes(8 * len(M)), RES)
    s.send_blob(open(os.path.join(HERE, "phi0test.bin"), "rb").read(), CODE)
    s.finish(CODE)
    raw = send.read_memory(port, RES, 8 * len(M), 5)
    deltas = []
    for i in range(len(M)):
        t0, t1 = struct.unpack_from("<II", raw, 8 * i)
        deltas.append((t1 - t0) & 0xFFFFFFFF)
    return deltas


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", required=True, help="a2kit receiver's serial port")
    ap.add_argument("--repeat", type=int, default=5)
    a = ap.parse_args()
    port = send.open_port(a.port, 115200)
    s = send.Sender(port, retries=5)
    bad = 0
    overheads = set()
    for r in range(a.repeat):
        d = one_run(s, port)
        base = d[0] - (PASS_CYCLES * M[0] - 1)       # cycles outside the loop, the same each time
        overheads.add(base)
        errs = [d[i] - d[0] - PASS_CYCLES * (M[i] - M[0]) for i in range(1, len(M))]
        ok = all(e == 0 for e in errs)
        bad += 0 if ok else 1
        print("run %2d: counts %s  outside the loop %d  error vs the 6502 %s  %s" % (
            r + 1, d, base, errs, "ok" if ok else "DIFFERENT"))
    print("outside-the-loop overhead seen: %s" % sorted(overheads))
    print("PASS" if bad == 0 else "FAIL %d of %d runs differ" % (bad, a.repeat))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
