"""Live hi-res pictures with sound over Wi-Fi: dpav on the Apple II, for the Wi-Fi firmware.

Turns a video and its sound into one stream, 7.49 pictures and 6,239 samples a second, and sends it to the
card while the Apple II plays it: any length, because nothing has to fit on the card.

  python3 PATH/tools/dpav_run.py --port /dev/ttyS0 --host a2pico-1234.local VIDEO [--wav SOUND.wav]
      [--src-fps N] [--dither threshold] [--seconds S] [--one-level] [--save FILE]     (from an a2kit checkout)

VIDEO: a folder of frames, an animated GIF or a video file (needs ffmpeg; its sound too, without --wav).
--one-level plays the same level on both channels, for comparison. Without --port it only writes --save.
Checks the last picture on the screen at the end.
"""
import argparse
import io
import os
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(os.getcwd(), "tools"))
import dpavlib as av  # noqa: E402
import dpwifi  # noqa: E402


def sound(path, seconds, one_level):
    """The volume levels, two a sample, for a WAV file (or a video's sound)."""
    import audioconv
    import numpy as np
    with tempfile.TemporaryDirectory() as tmp:
        if not path.lower().endswith(".wav"):
            wav = os.path.join(tmp, "sound.wav")
            r = subprocess.run(["ffmpeg", "-v", "error", "-t", "%g" % seconds, "-i", path, "-vn", "-ac", "1",
                                "-af", "aresample=async=1:first_pts=0", wav])     # (silence first if it starts late)
            if r.returncode:
                sys.exit("no sound in %s: give one with --wav" % path)
            path = wav
        x, rate = audioconv.load_wav(path)
    x = audioconv.compress(audioconv.resample(x[:int(seconds * rate)], rate, av.RATE), av.RATE)
    peak = np.abs(x).max() if len(x) else 0
    x = x / peak * 0.95 if peak else x
    if one_level:
        return np.repeat(audioconv.ay_levels(x, True, av.RATE), 2)
    want = 0.5 + 0.48 * x                                   # from silence up to the middle, and back at the end
    n = min(int(0.03 * av.RATE), len(want) // 2)
    ramp = np.linspace(0, 1, n)
    want[:n] *= ramp
    want[len(want) - n:] *= ramp[::-1]
    return av.two_levels(want, audioconv.AY_LEVELS)


class Source(io.BytesIO):
    """The stream, and when the card last took some of it"""
    taken = 0.0

    def read(self, n=-1):
        self.taken = time.monotonic()
        return super().read(n)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("video")
    ap.add_argument("--wav")
    ap.add_argument("--src-fps", type=float, help="frames a second of a folder or GIF (default: 7.49, as played)")
    ap.add_argument("--seconds", type=float, default=600.0, help="at most (default %(default)g)")
    ap.add_argument("--dither", choices=("atkinson", "ordered", "threshold"), default="ordered")
    ap.add_argument("--one-level", action="store_true")
    ap.add_argument("--save", help="write the stream to this file")
    ap.add_argument("--port", help="a2kit receiver's serial port")
    ap.add_argument("--host", help="the card's name or address on the network")
    a = ap.parse_args()
    if bool(a.port) != bool(a.host) or not (a.port or a.save):
        ap.error("--port and --host together, or --save")
    import narrate
    levels = bytes(sound(a.wav or a.video, a.seconds, a.one_level))
    pages = narrate.load_screens(a.video, av.FPS, a.src_fps or av.FPS, a.seconds, a.dither)
    pages = pages[1:] or pages                              # (a picture is shown when its sound has been heard)
    size = av.PASSES * 2
    levels += bytes(-len(levels) % size)
    n = max(len(pages), len(levels) // size)
    pages += [pages[-1]] * (n - len(pages))
    levels += bytes(n * size - len(levels))
    data = b"".join(av.lay_out(p, levels[i * size:][:size], i) for i, p in enumerate(pages)) + av.END
    print("%d pictures, %.1f s, %d bytes (%.0f KB/s)" % (n, n / av.FPS, len(data), len(data) * av.FPS / n / 1024))
    if a.save:
        with open(a.save, "wb") as f:
            f.write(data)
    if not a.port:
        return
    import send
    port = send.open_port(a.port, 115200)
    s = send.Sender(port, retries=5)
    with open(os.path.join(HERE, "dpav.bin"), "rb") as f:
        s.send_blob(f.read(), 0x6000)
    failed, began, source = [], threading.Event(), Source(data)

    def feed():
        try:
            result = dpwifi.stream(a.host, source, len(data), began.set)[0]
            if result:
                failed.append(dpwifi.RESULT.get(result, result))
        except (SystemExit, OSError) as e:
            failed.append(e)
        began.set()

    threading.Thread(target=feed, daemon=True).start()      # first, so an old stream's rest isn't played
    began.wait()
    time.sleep(0.5)                                         # (a card busy with another computer drops it at once)
    if failed:
        sys.exit("the stream failed: %s" % failed[0])
    s.finish(0x6000)
    start, res, told = time.monotonic(), None, False
    port.timeout = 0.2
    # A slow network makes it pause, for as long as it likes; but once the card takes nothing more, what it
    # holds is played in 4 seconds.
    while res is None and time.monotonic() - max(start, source.taken) < 30:
        if failed and not told:
            print("the stream failed: %s" % failed[0])
            told = True
        try:
            got = send.read_memory(port, 0x6400, 8, 1)
            res = got if got[7] == 0xA5 else None
        except IOError:
            pass
    if res is None:
        sys.exit("no answer from the receiver: dpav is still waiting for a stream; a key on the Apple II stops it")
    port.timeout = 2.0
    shown, how, waits = res[0] | res[1] << 8, res[2], (res[3] | res[4] << 8) - (res[2] != 2)
    if res[5]:
        print("no vertical blank found (%d times): pictures can tear" % res[5])
    print("%d of %d pictures; %s; the sound stood still for the network %d time(s)" % (
        shown, n, {0: "to the end", 1: "the stream was broken off", 2: "stopped by a key"}.get(how, how), waits))
    ok = how == 0 and shown == n % 65536 and not res[5] and not waits and not failed
    if how == 0 and shown == n % 65536:
        base = 0x4000 if n % 2 else 0x2000
        got = send.read_memory(port, base, 8192, 5)
        bad = sum(got[i] != (pages[-1][i] if pages[-1][i] != av.MARK else av.MARK ^ 0x40) for i in range(8192) if i % 128 < 120)
        print("last picture: %d of 7680 bytes differ" % bad)
        ok = ok and not bad
    print("PASS" if ok else "FAIL")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
