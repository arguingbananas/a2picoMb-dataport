"""Test dpinput.py's Steer against the firmware's own protocol code (dataport/dp_net.c, compiled for this
computer) behind a local connection, with a stand-in for dplive that reads the stream at the 6502's speed.
Needs a C compiler: python3 tools/sim_dpinput.py"""
import ctypes
import os
import socket
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import dpinput  # noqa: E402
import dpwifi  # noqa: E402

SHIM = """
#include "dataport.h"
#include "dp_net.h"
uint32_t dp_test_bus;
unsigned rd(unsigned r) { dp_devsel_read(r); return dp_test_bus; }
void wr(unsigned r, unsigned v) { dp_devsel_write(r, v); }
int turn(uint8_t *reply) { int a = dpn_reply(reply); dp_net_step(); dp_task(); return a; }
void page(uint8_t *to) { for (int i = 0; i < 256; i++) to[i] = rd(0xE); }
"""
SPEED = 8192 / 0.0855                       # bytes a second, as dplive reads


def library():
    with tempfile.TemporaryDirectory() as d:
        c, so = os.path.join(d, "shim.c"), os.path.join(d, "shim.so")
        with open(c, "w") as f:
            f.write(SHIM)
        subprocess.run(["cc", "-shared", "-fPIC", "-O1", "-DA2PICOMB_WIFI=1", "-o", so, c]
                       + [ROOT + "/dataport/%s.c" % n for n in ("dp_net", "dp_cmd", "dp_input", "dataport", "clipdec")]
                       + ["-I" + ROOT + "/tests/host/dp_stubs", "-I" + ROOT + "/dataport"], check=True)
        lib = ctypes.CDLL(so)
    lib.dpn_event.restype = lib.dpn_end.restype = ctypes.c_bool         # (an int would have stray bits above it)
    return lib


LIB = library()


class Card(threading.Thread):
    """wifi.c and the Apple II: one connection, then it ends. keys = [(seconds, key)]; reads until 'stop_at'."""
    def __init__(self, keys=(), stop_at=None, takes_over=None):
        super().__init__(daemon=True)
        self.listen = socket.create_server(("127.0.0.1", 0))
        dpwifi.PORT = self.listen.getsockname()[1]
        self.todo, self.stop_at, self.takes_over = list(keys), stop_at, takes_over
        self.shown, self.most_waiting = [], 0           # (seconds, picture's first byte)
        self.start()

    def run(self):
        sock = self.listen.accept()[0]
        sock.setblocking(False)
        reply, event, page = (ctypes.create_string_buffer(n) for n in (16, 20, 256))
        LIB.dpn_open()
        begun, kept, picture, t0, closed = None, b"", b"", time.monotonic(), False
        while True:
            try:
                part = sock.recv(1460) if not kept and not closed else b"-"
                if part == b"":
                    closed = True
                elif not closed and not kept:
                    kept = part
            except BlockingIOError:
                pass
            except OSError:
                break
            if kept:
                kept = kept[LIB.dpn_data(kept, len(kept)):]
            if closed and not LIB.dpn_end(not kept):
                break
            try:
                if LIB.turn(reply):
                    sock.sendall(reply.raw)
                elif LIB.dpn_event(event):
                    sock.sendall(event.raw)
                    LIB.dpn_event_sent()
            except OSError:
                break
            now = time.monotonic() - t0
            if self.takes_over and now > self.takes_over:
                LIB.wr(9, 1)
                self.takes_over = None
            while self.todo and now > self.todo[0][0]:
                LIB.wr(4, self.todo.pop(0)[1])
            waiting = LIB.rd(7)
            self.most_waiting = max(self.most_waiting, waiting)
            if LIB.rd(0xA) in (7, 8) and waiting and not (self.stop_at and now > self.stop_at):
                begun = begun or (now, 0)
                if now >= begun[0] + begun[1] / SPEED:
                    LIB.page(page)
                    picture += page.raw
                    begun = (begun[0], begun[1] + 256)
                    if begun[1] / SPEED < now - begun[0] - 0.01:    # it had to wait: no catching up
                        begun = (now - begun[1] / SPEED, begun[1])
                    if len(picture) == 8192:
                        self.shown.append((now, picture[0]))
                        picture = b""
            time.sleep(0.0002)
        LIB.dpn_close()
        LIB.turn(reply)
        LIB.turn(reply)
        sock.close()


def check(name, ok, *what):
    print("  %-64s %s" % (name, "ok" if ok else "FAILED " + repr(what)))
    if not ok:
        sys.exit(1)


def main():
    keys = [(0.5 + 0.13 * i, 65 + i) for i in range(20)]
    card = Card(keys)
    with dpinput.Steer("127.0.0.1") as s:
        n, got, t0 = 0, [], time.monotonic()
        while time.monotonic() - t0 < 4 and s.wait(2):
            got += s.keys()
            s.show(bytes([got[-1] if got else 0]) + bytes(8191))        # the picture says which key it has seen
            n += 1
        check("the card has it all at the end", s.finish(), s.answer)
    card.join(5)
    check("every key, in order", got == [k for _, k in keys] and s.lost == 0, got)
    check("pictures (%d, the last two still on the card), %.1f a second" % (n, n / 4), n - 2 <= len(card.shown) <= n and n >= 44, n, len(card.shown))
    check("never more than 2 pictures on the card (%d pages)" % card.most_waiting, card.most_waiting <= 64)
    late = []
    for t, k in keys:
        late.append(next(u for u, seen in card.shown if seen >= k) - t)
    check("from a key to its picture: %.0f ms, at most %.0f" % (1000 * sorted(late)[10], 1000 * max(late)), max(late) < 0.25, late)

    card = Card([(0.3 + 0.13 * i, 65) for i in range(12)])
    with dpinput.Steer("127.0.0.1", ahead=0) as s:                      # each picture only when the last is all read
        n, t0 = 0, time.monotonic()
        while time.monotonic() - t0 < 2 and s.wait(1):
            s.show(bytes(8192))
            n += 1
        check("one picture at a time (%d)" % n, n > 18 and not s.stopped and time.monotonic() - t0 >= 2, n)
        check("... to the end", s.finish(), s.answer)
    card.join(5)
    card = Card([(0.2, 65)], stop_at=1)
    with dpinput.Steer("127.0.0.1") as s:
        while s.wait(1):
            s.show(bytes(8192))
        check("a player that stops reading is noticed", s.answer is None and not s.stopped)
    card.join(5)
    card = Card([(0.5, 27)], stop_at=0.5)
    with dpinput.Steer("127.0.0.1") as s:
        t0 = time.monotonic()
        while s.wait(5):
            s.show(bytes(8192))
        check("ESC ends it at once", s.stopped and time.monotonic() - t0 < 0.8 and s.keys() == [27], time.monotonic() - t0)
    card.join(5)
    card = Card(takes_over=0.5)
    with dpinput.Steer("127.0.0.1") as s:
        while s.wait(3):
            s.show(bytes(8192))
        check("... and one that begins an upload", s.answer and s.answer[2] == 2, s.answer)
    card.join(5)
    old = socket.create_server(("127.0.0.1", 0))                        # a card from before this: bad request
    dpwifi.PORT = old.getsockname()[1]

    def refuse():
        c = old.accept()[0]
        c.recv(16)
        c.sendall(b"A2DN\x01\x04\x03" + bytes(9))
        time.sleep(1)
    threading.Thread(target=refuse, daemon=True).start()
    try:
        dpinput.Steer("127.0.0.1")
        check("older firmware", False)
    except SystemExit as e:
        check("older firmware says so", "another version" in str(e), e)
    print("dpinput: all checks passed")


if __name__ == "__main__":
    main()
