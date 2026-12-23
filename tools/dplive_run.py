"""Show live hi-res pictures over Wi-Fi on the Apple II with dplive, for the Wi-Fi firmware.

Sends raw 8 KB hi-res pages (a clip made with a2pc.py --raw, or several, one after the other) to the card
while the Apple II shows them, about 11.7 a second: any length, because nothing has to fit on the card.

  python3 PATH/tools/dplive_run.py --port /dev/ttyS0 --host a2pico-1234.local PAGES.bin [MORE.bin ...]
      [--loop N] [--record OUT.mkv]                                    (from an a2kit checkout)

Checks the last picture on the screen at the end. --record records it with a video grabber (/dev/video0).
"""
import argparse
import os
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(os.getcwd(), "tools"))
import dpwifi  # noqa: E402
import send  # noqa: E402

PICTURE, FPS = 8192, 11.7


class Pages:
    """The files one after the other, 'loops' times over."""

    def __init__(self, blobs, loops):
        self.blobs, self.order, self.at, self.part = blobs, list(range(len(blobs))) * loops, 0, 0

    def read(self, n):
        if self.part == len(self.order):
            return b""
        blob = self.blobs[self.order[self.part]]
        data = blob[self.at:self.at + n]
        self.at += len(data)
        if self.at == len(blob):
            self.at, self.part = 0, self.part + 1
        return data


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", required=True, help="a2kit receiver's serial port")
    ap.add_argument("--host", required=True, help="the card's name or address on the network")
    ap.add_argument("--loop", type=int, default=1)
    ap.add_argument("--record", metavar="OUT.mkv")
    ap.add_argument("pages", nargs="+", help="raw hi-res pages, 8192 bytes each")
    a = ap.parse_args()
    blobs = [open(os.path.expanduser(p), "rb").read() for p in a.pages]
    if any(not b or len(b) % PICTURE for b in blobs) or a.loop < 1:
        ap.error("each file must be a whole number of 8192-byte pictures, and --loop at least 1")
    total = sum(len(b) for b in blobs) * a.loop
    n = total // PICTURE
    if n > 65535:
        ap.error("at most 65535 pictures")

    rec = None
    if a.record:
        rec = subprocess.Popen(["ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "v4l2", "-input_format", "yuyv422",
                                "-video_size", "720x480", "-i", "/dev/video0", "-t", str(int(n / FPS + 12)),
                                "-c:v", "ffv1", "-y", a.record])
        time.sleep(2)
    port = send.open_port(a.port, 115200)
    s = send.Sender(port, retries=5)
    s.send_blob(open(os.path.join(HERE, "dplive.bin"), "rb").read(), 0x6000)
    answer, began = {}, threading.Event()

    def feed():
        try:
            answer["reply"] = dpwifi.stream(a.host, Pages(blobs, a.loop), total, began.set)
        except (SystemExit, OSError) as e:
            answer["error"] = str(e)
            began.set()

    feeder = threading.Thread(target=feed, daemon=True)
    feeder.start()                              # first, so an old stream's rest isn't shown
    began.wait()
    time.sleep(0.5)                             # (a card busy with another computer drops it at once)
    if "error" in answer:                       # nothing is running on the Apple II yet
        if rec:
            rec.terminate()
            rec.wait()
        sys.exit(answer["error"])
    s.finish(0x6000)
    start, res, told = time.monotonic(), None, False
    port.timeout = 0.2
    while res is None and time.monotonic() - start < n / 5 + 30:
        if "error" in answer and not told:
            print("the stream failed:", answer["error"])
            told = True
        try:
            got = send.read_memory(port, 0x6400, 8, 1)
            res = got if got[7] == 0xA5 else None
        except IOError:
            pass
    took = time.monotonic() - start
    port.timeout = 2.0
    if res is None:
        sys.exit("no answer from the receiver after %.0f s (a key on the Apple II stops dplive)" % took)
    shown, how, waits = res[0] | res[1] << 8, res[2], res[3] | res[4] << 8
    print("%d of %d pictures in %.1f s = %.1f a second; %s; waited for the network %d time(s)" % (
        shown, n, took, shown / took, {0: "to the end", 1: "the stream was broken off", 2: "stopped by a key"}.get(how, how), waits))
    ok = how == 0 and shown == n
    if shown:
        want = blobs[-1][-PICTURE:] if ok else None
        page = 0x4000 if shown % 2 else 0x2000
        if want:
            screen = send.read_memory(port, page, PICTURE, 5)
            bad = sum(x != y for x, y in zip(screen, want))
            print("last picture (page $%04X): %d of 8192 bytes differ" % (page, bad))
            ok = ok and not bad
    if rec:
        rec.wait()
        print("recorded:", a.record)
    print("PASS" if ok else "FAIL")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
