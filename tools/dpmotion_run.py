"""Fast live hi-res pictures with sound over Wi-Fi: dpmotion on the Apple II, for the Wi-Fi firmware.

  python3 PATH/tools/dpmotion_run.py --port /dev/ttyS0 --host ADDRESS VIDEO [--wav SOUND.wav | --silent]
      [--src-fps N] [--dither threshold] [--period CYCLES] [--seconds S] [--loop N] [--record OUT.mkv]                        (from an a2kit checkout)
"""
import argparse
import os
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [os.path.join(os.getcwd(), "tools"), HERE]
import dpmotionlib as dm  # noqa: E402
from dpav_run import Source  # noqa: E402
import dpwifi  # noqa: E402


def load_sound(path, seconds):
    import audioconv
    with tempfile.TemporaryDirectory() as tmp:
        if not path.lower().endswith(".wav"):
            wav = os.path.join(tmp, "sound.wav")
            if subprocess.run(["ffmpeg", "-v", "error", "-t", "%g" % seconds, "-i", path, "-vn", "-ac", "1",
                               "-af", "aresample=async=1:first_pts=0", wav]).returncode:
                sys.exit("no sound in %s: give one with --wav, or use --silent" % path)
            path = wav
        x, rate = audioconv.load_wav(path)
    return x[:int(seconds * rate)], rate


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("video")
    ap.add_argument("--wav", help="the sound (default: the video's own)")
    ap.add_argument("--silent", action="store_true")
    ap.add_argument("--period", type=int, default=dm.PERIOD, help="cycles a sample: more is faster motion, less is clearer sound (default %(default)s)")
    ap.add_argument("--src-fps", type=float, help="of a folder or GIF (default: 59.9, every field a frame)")
    ap.add_argument("--seconds", type=float, default=60.0,
                    help="how much of the video at most (default %(default)g); a minute takes about 1 GB of the computer's memory")
    ap.add_argument("--dither", choices=("atkinson", "ordered", "threshold"), default="ordered")
    ap.add_argument("--loop", type=int, default=1)
    ap.add_argument("--record")
    ap.add_argument("--port", help="(leave out to only plan it)")
    ap.add_argument("--host")
    a = ap.parse_args()
    if bool(a.port) != bool(a.host):
        ap.error("--port and --host together")
    if not 150 <= a.period <= 400 or a.loop < 1:
        ap.error("--period: 150 to 400; --loop: 1 or more")
    import narrate
    import send
    rate = dm.FPS
    pages = [dm.clean(p) for p in narrate.load_screens(a.video, rate, a.src_fps or rate, a.seconds, a.dither)] * a.loop
    fields = max(1, len(pages) - 1)
    line, shown = dm.plan(lambda i: pages[min(i, len(pages) - 1)], fields, a.period, not a.silent)
    if not a.silent:
        import numpy as np
        once = len(pages) / a.loop / rate                   # (every time round begins with the sound's beginning)
        x, r = load_sound(a.wav or a.video, once)
        x = np.tile(np.pad(x, (0, max(0, round(once * r) - len(x)))), a.loop)
        dm.fill_in(line, dm.smooth(x, r, a.period))
    data = bytes(line.out)
    secs = shown[-1][0] / rate
    print("%d pictures in %.1f s: %.1f a second; %.0f KB/s" % (len(shown), secs, len(shown) / secs, len(data) / secs / 1024))
    if not a.port:
        return
    port = send.open_port(a.port, 115200)
    s = send.Sender(port, retries=5)
    with open(os.path.join(HERE, "dpmotion.bin"), "rb") as f:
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

    threading.Thread(target=feed, daemon=True).start()
    began.wait()
    time.sleep(0.5)
    if failed:
        sys.exit("the stream failed: %s" % failed[0])
    rec = a.record and subprocess.Popen(["ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "v4l2", "-input_format", "yuyv422",
                                         "-video_size", "720x480", "-i", "/dev/video0", "-t", "%g" % (secs + 3), "-c:v", "ffv1", "-y", a.record])
    if rec:
        time.sleep(1)
    s.finish(0x6000)
    start, res, told = time.monotonic(), None, False
    port.timeout = 0.2
    # A slow network makes it pause, for as long as it likes; but once nothing more is taken from here, there is
    # at most the whole of it left to play (a long still scene is few bytes, and fits in the card's buffer).
    grace = 30 + secs
    while res is None and time.monotonic() - max(start, source.taken) < grace:
        if failed and not told:
            print("the stream failed: %s" % failed[0])
            told = True
        try:
            got = send.read_memory(port, 0x6400, 8, 1)
            res = got if got[7] == 0xA5 else None
        except IOError:
            pass
    took = time.monotonic() - start
    port.timeout = 2.0
    if rec:
        rec.wait()
    if res is None:
        sys.exit("no answer from the receiver (a key on the Apple II stops dpmotion)")
    n, how, waits = res[0] | res[1] << 8, res[2], res[3] | res[4] << 8
    print("%d of %d pictures in %.1f s (planned %.1f); %s; %d waits for the network; %d blanks not found; %s" % (
        n, len(shown), took, secs, {0: "to the end", 1: "broken off", 2: "a key", 3: "not a stream for dpmotion, or damaged"}.get(how, how), waits, res[5], failed or "sent"))
    ok = how == 0 and n == len(shown) % 65536 and not waits and not res[5]
    if how == 0:
        for back in range(min(2, n)):                             # both pages: the last picture and the one before
            got = send.read_memory(port, 0x4000 if (n - back) % 2 else 0x2000, 8192, 5)
            bad = sum(got[i] != shown[-1 - back][2][i] for i in range(8192) if dm.SEEN[i])
            print("picture %d: %d of 7680 bytes differ" % (n - back, bad))
            ok = ok and not bad
    print("PASS" if ok else "FAIL")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
