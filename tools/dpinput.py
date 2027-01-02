"""Steer pictures on the Apple II with its own keyboard and joystick, for the Wi-Fi firmware.

The computer draws, the Apple II shows (dplive) and sends its keys and joystick back:

  python3 PATH/tools/dpinput.py --port /dev/ttyS0 --host a2pico-1234.local      (from an a2kit checkout)

shows a square to steer with I J K M or the arrows, and the keys typed; ESC on the Apple II or Ctrl-C here
ends it. --joystick: with the joystick too (without one plugged in, the Apple II reads 255, 255: a corner). Steer is the part for other programs:

    with Steer(host) as s:              # then start dplive with FLAGS $80 (keys) or $C0 (and joystick)
        while s.wait(5):                # until it is time for the next picture; False: dplive has stopped
            for key in s.keys(): ...    # ASCII codes, in order
            s.joystick, s.buttons       # (0-255, 0-255) or None; bits 0-2
            s.show(page)                # 8192 bytes, as the 6502 has them at $2000
Needs Pillow (in a2kit's requirements) for the square.
"""
import argparse
import os
import select
import signal
import socket
import struct
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(os.getcwd(), "tools"))
import dpwifi  # noqa: E402

PICTURE = 8192
EVENT = struct.Struct("<4sBBBBBB6sI")       # dataport/dp_net.h
EVERY = 1024                                # the card tells how far the 6502 is after each of these
AHEAD = 3072                                # send the next picture when this much of the last is left to read


class Steer:
    def __init__(self, host, ahead=AHEAD):
        try:
            self.sock = socket.create_connection((host, dpwifi.PORT), timeout=10)
        except OSError as e:
            raise SystemExit("can't reach the card at %s: %s" % (host, e))
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))  # (dpwifi.request() says why)
        self.sock.sendall(struct.pack("<4sBBBBII", b"A2DN", 1, ord("L"), 1, 0, 0, EVERY))
        self.ahead, self.sent, self.read, self.pending = ahead, 0, 0, b""
        self.joystick, self.buttons, self.lost, self.answer = None, 0, 0, None
        self._keys, self.stopped = [], False
        self._receive(5)                        # the first comes at once
        if self.answer:
            self.sock.close()
            raise SystemExit("the card: %s" % dpwifi.RESULT.get(self.answer[2], self.answer[2]))

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.sock.close()

    def _receive(self, seconds):
        """Wait for a message, at most so long, and take in all that are there."""
        if not select.select([self.sock], [], [], seconds)[0]:
            return
        try:
            part = self.sock.recv(4096)
        except OSError:
            part = b""
        if not part:
            raise SystemExit("the card closed the connection: it is busy with another computer, or was restarted")
        self.pending += part
        while len(self.pending) >= 16:
            if self.pending[:4] == b"A2DN":
                self.answer = dpwifi.REPLY.unpack(self.pending[:16])
                self.pending = self.pending[16:]
                continue
            if self.pending[:4] != b"A2IN":
                raise SystemExit("that isn't a data port card's message")
            if len(self.pending) < EVENT.size:
                break
            _, _, n, x, y, buttons, lost, keys, self.read = EVENT.unpack(self.pending[:EVENT.size])
            self.pending = self.pending[EVENT.size:]
            self._keys += keys[:n]
            self.stopped = self.stopped or 27 in keys[:n]       # ESC ends dplive
            self.joystick = (x, y) if buttons & 0x80 else None
            self.buttons, self.lost = buttons & 7, lost

    def left(self):
        """Bytes sent that the 6502 hasn't read."""
        return self.sent - self.read & 0xFFFFFFFF

    def wait(self, seconds=None):
        """Until the next picture is due. False: ESC was pressed, the card has ended the stream (the 6502 began
        something else), or nothing was read for so many seconds."""
        end, before = time.monotonic() + (seconds or 0), self.read
        self._receive(0)
        while self.answer is None and not self.stopped and self.left() > self.ahead:
            self._receive(0.05)
            if self.read != before:
                end, before = time.monotonic() + (seconds or 0), self.read
            if seconds and time.monotonic() > end:
                return False
        return self.answer is None and not self.stopped

    def keys(self):
        keys, self._keys = self._keys, []
        return keys

    def show(self, page):
        if len(page) != PICTURE:
            raise ValueError("a picture is %d bytes" % PICTURE)
        self.sent = self.sent + PICTURE & 0xFFFFFFFF
        self.sock.sendall(page)

    def finish(self):
        """All sent: the 6502 shows what is left and stops. Returns whether the card had it all."""
        self.sock.shutdown(socket.SHUT_WR)
        end = time.monotonic() + 10
        while self.answer is None and time.monotonic() < end:
            self._receive(0.5)
        return self.answer is not None and self.answer[2] == 0


def hires(image):
    """A 280x192 black and white Pillow picture as the 6502 has it at $2000."""
    page, px = bytearray(PICTURE), image.load()
    for y in range(192):
        at = (y & 7) << 10 | (y >> 3 & 7) << 7
        at += (y >> 6) * 40
        for x in range(280):
            if px[x, y]:
                page[at + x // 7] |= 1 << x % 7
    return bytes(page)


class Square:
    """The picture to steer."""
    MOVES = {ord(k): d for keys, d in (("Jj\x08", (-1, 0)), ("Kk\x15", (1, 0)), ("Ii\x0b", (0, -1)), ("Mm\x0a", (0, 1))) for k in keys}

    def __init__(self):
        self.x, self.y, self.typed = 140, 100, ""

    def key(self, k):
        dx, dy = self.MOVES.get(k, (0, 0))
        self.x, self.y = min(270, max(9, self.x + 10 * dx)), min(182, max(30, self.y + 10 * dy))
        self.typed = (self.typed + (chr(k) if 32 <= k < 127 else "^" + chr(64 + k) if k < 32 else "?"))[-30:]

    def stick(self, joystick):
        def step(v):
            return 0 if abs(v - 128) < 32 else (v - 128) // 12
        self.x, self.y = min(270, max(9, self.x + step(joystick[0]))), min(182, max(30, self.y + step(joystick[1])))

    def draw(self, buttons, note=""):
        from PIL import Image, ImageDraw
        im = Image.new("1", (280, 192))
        d = ImageDraw.Draw(im)
        d.rectangle((0, 20, 279, 191), outline=1)
        d.rectangle((self.x - 8, self.y - 8, self.x + 8, self.y + 8), outline=1, fill=1 if buttons else 0)
        d.text((2, 4), "KEYS: " + self.typed, fill=1)
        d.text((180, 4), note, fill=1)
        return hires(im)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", required=True, help="a2kit receiver's serial port")
    ap.add_argument("--host", required=True, help="the card's name or address on the network")
    ap.add_argument("--joystick", action="store_true", help="there is one")
    ap.add_argument("--seconds", type=float, help="end by itself after so long")
    a = ap.parse_args()
    import send
    with open(os.path.join(HERE, "dplive.bin"), "rb") as f:
        code = bytearray(f.read())
    code[3] = 0xC0 if a.joystick else 0x80
    port = send.open_port(a.port, 115200)
    s = send.Sender(port, retries=5)
    s.send_blob(bytes(code), 0x6000)
    square, pictures, count, stop, stopped = Square(), 0, 0, [], False
    changed, delays = [], []                    # for each key: when it came, and the stream's end of the picture that shows it
    with Steer(a.host) as steer:
        s.finish(0x6000)
        signal.signal(signal.SIGINT, lambda *_: stop.append(1))
        start = time.monotonic()
        while not stop and not (a.seconds and time.monotonic() - start > a.seconds):
            if not steer.wait(5):
                stopped = True
                break
            now = time.monotonic()
            for k in steer.keys():
                square.key(k)
                count += 1
                changed.append((now, steer.sent + PICTURE))
            if steer.joystick:
                square.stick(steer.joystick)
            steer.show(square.draw(steer.buttons, "%d PICTURES" % pictures))
            pictures += 1
            while changed and steer.read >= changed[0][1]:
                delays.append(now - changed.pop(0)[0])
        took = time.monotonic() - start
        if not stopped:
            steer.finish()
        print("%d pictures in %.1f s = %.1f a second; %d keys, %d lost%s%s" % (
            pictures, took, pictures / took, count, steer.lost,
            "; joystick %d, %d" % steer.joystick if steer.joystick else "",
            "; stopped on the Apple II" if stopped else ""))
        if delays:
            delays.sort()
            print("from a key's arrival here to its picture on the screen: %.0f ms (longest %.0f)" % (
                1000 * delays[len(delays) // 2], 1000 * delays[-1]))


if __name__ == "__main__":
    main()
