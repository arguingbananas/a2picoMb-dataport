"""livestream_check.py: does every byte of a live Wi-Fi stream reach the Apple II, once and in order?

For the Wi-Fi builds. Runs livestream.bin on the Apple II (make -C tests/hardware SLOT=n), streams random
bytes to the card and compares the two check bytes the 6502 made for each 256-byte page.

  python3 PATH/tests/hardware/livestream_check.py --port /dev/ttyS0 --host a2pico-1234.local
      [--bytes 1000000] [--pause MS] [--break-at N] [--endless] [--repeat N]     (from an a2kit checkout)

--pause makes the 6502 wait that long after every page: the card has to hold the computer back.
--break-at drops the connection after N bytes: the 6502 has to see that, and what came before must be right.
--endless doesn't tell the card the length: the stream ends when the computer closes its sending side.
"""
import argparse
import os
import socket
import struct
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.getcwd(), "tools"))
import send  # noqa: E402

CODE, SUMS, RES, PAUSE = 0x6000, 0x2000, 0x6400, 0x6440


def sums(data):
    out = bytearray()
    data += bytes(-len(data) % 256)                 # the card fills up the last page with zeros
    for p in range(0, len(data), 256):
        a = b = 0
        for x in data[p:p + 256]:
            a = a + x & 255
            b = b + a & 255
        out += bytes((a, b))
    return bytes(out)


def feed(host, data, break_at, endless, result):
    try:
        with socket.create_connection((host, 6502), timeout=10) as s:
            s.settimeout(None)
            # Leaving before the answer resets the connection, so that the card isn't kept busy (dpwifi.py)
            s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
            s.sendall(struct.pack("<4sB1sHII", b"A2DN", 1, b"L", 0, 0 if endless else len(data), 0))
            t = time.monotonic()
            s.sendall(data if break_at is None else data[:break_at])
            if break_at is not None:
                time.sleep(0.5)
                return
            if endless:
                s.shutdown(socket.SHUT_WR)
            s.settimeout(120)
            got = b""
            while len(got) < 16:
                part = s.recv(16 - len(got))
                if not part:
                    raise OSError("the card closed the connection")
                got += part
            s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 0, 0))
            result["reply"], result["seconds"] = got, time.monotonic() - t
    except OSError as e:
        result["error"] = str(e)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", required=True, help="a2kit receiver's serial port")
    ap.add_argument("--host", required=True, help="the card's name or address on the network")
    ap.add_argument("--bytes", type=int, default=1000000)
    ap.add_argument("--pause", type=int, default=0, metavar="MS")
    ap.add_argument("--break-at", type=int)
    ap.add_argument("--endless", action="store_true")
    ap.add_argument("--repeat", type=int, default=1)
    a = ap.parse_args()
    if not 1 <= a.bytes <= 8192 * 256 or not 0 <= a.pause <= 255:
        sys.exit("--bytes: 1 to 2097152; --pause: 0 to 255")
    port = send.open_port(a.port, 115200)
    s = send.Sender(port, retries=5)
    failed = False
    for r in range(a.repeat):
        data = os.urandom(a.bytes)
        want = sums(data)
        s.send_blob(bytes((a.pause,)), PAUSE)
        s.send_blob(open(os.path.join(HERE, "livestream.bin"), "rb").read(), CODE)
        result = {}
        feeder = threading.Thread(target=feed, args=(a.host, data, a.break_at, a.endless, result), daemon=True)
        feeder.start()                              # first, so an old stream's end isn't taken for this one's
        time.sleep(1)
        s.finish(CODE)
        end = time.monotonic() + 60 + a.bytes / 20000 + a.bytes / 256 * a.pause / 900
        res = None
        port.timeout = 0.2
        while time.monotonic() < end and res is None:
            try:
                got = send.read_memory(port, RES, 8, 1)
                res = got if got[7] == 0xA5 else None
            except IOError:
                pass
        port.timeout = 2.0
        if res is None:
            sys.exit("run %d: the Apple II didn't finish (%s)" % (r + 1, result.get("error", "the stream was sent")))
        feeder.join(10)
        pages, how = res[0] | res[1] << 8, res[2]
        got = b""
        for at in range(0, 2 * pages, 4096):
            got += send.read_memory(port, SUMS + at, min(4096, 2 * pages - at), 5)
        bad = [p for p in range(pages) if got[2 * p:2 * p + 2] != want[2 * p:2 * p + 2]]
        if a.break_at is None:
            reply = result.get("reply", bytes(16))
            ok = (not bad and how == 0 and pages == len(want) // 2 and reply[5] == 0
                  and struct.unpack_from("<I", reply, 8)[0] == a.bytes)
            speed = "%.1f s, %.1f KB/s" % (result["seconds"], a.bytes / result["seconds"] / 1000) if "seconds" in result else result.get("error", "no answer")
        else:
            ok = not bad and how == 1 and pages <= a.break_at // 256
            speed = "broken off after %d bytes" % a.break_at
        print("run %d: %d of %d pages, %d wrong%s, ended %d; %s: %s" % (
            r + 1, pages, len(want) // 2, len(bad), " (first %d)" % bad[0] if bad else "", how, speed, "ok" if ok else "FAIL"))
        failed |= not ok
    print("FAIL" if failed else "PASS")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
