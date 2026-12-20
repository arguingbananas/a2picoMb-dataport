"""mvplay.py: play the music video once with dpplayd (the card must hold the .a2pd clip) and check it:
frames, late frames, vsync give-ups, early stop (the runaway guard), last frame against the raw clip.
One result line; exit 0 if every frame played with no stop and the last frame exact.
  (from an a2kit checkout) python3 mvplay.py --clip RAW.bin [--port /dev/ttyS0] [--record OUT.mkv]
"""
import argparse, os, subprocess, sys, time
sys.path.insert(0, os.path.join(os.getcwd(), "tools"))
import send
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import mvtrack

ap = argparse.ArgumentParser()
ap.add_argument("--clip", required=True)
ap.add_argument("--port", default="/dev/ttyS0")
ap.add_argument("--frames", type=int, help="frames to play, from the start (default: the whole clip)")
ap.add_argument("--record")
a = ap.parse_args()
raw = open(os.path.expanduser(a.clip), "rb").read(); nf = len(raw) // 8192
if a.frames is None:
    a.frames = nf
if not 1 <= a.frames <= nf:
    ap.error("--frames must be 1 to %d, the clip's length (the byte stream doesn't loop cleanly)" % nf)
rec = None
if a.record:
    rec = subprocess.Popen(["ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "v4l2", "-input_format", "yuyv422",
                            "-video_size", "720x480", "-i", "/dev/video0", "-t", str(a.frames / 10 + 6), "-c:v", "ffv1", "-y", a.record])
    time.sleep(2)
p = send.open_port(a.port, 115200); s = send.Sender(p, retries=5)
trk, _ = mvtrack.track(a.frames)
s.send_blob(trk, 0x6800)
s.send_blob(bytes([a.frames & 0xFF, a.frames >> 8, 0]), 0x6440)
s.send_blob(open(os.path.join(HERE, "dpplayd.bin"), "rb").read(), 0x6000)
s.finish(0x6000)
t0 = time.time(); p.timeout = 0.3; r = None
while time.time() - t0 < a.frames / 10 + 40:
    try:
        r = send.read_memory(p, 0x6400, 8, 1)
        if r[7] == 0xA5:
            break
    except IOError:
        pass
p.timeout = 2.0
if rec:
    rec.wait()
if r is None or r[7] != 0xA5:
    print("FAIL no answer from the receiver after %.0f s" % (time.time() - t0)); sys.exit(1)
n, giveups, late, stopped = r[0] | r[1] << 8, r[4], r[5], r[6]
last = (n - 1) % nf if n else 0
page = 0x4000 if (n - 1) % 2 == 0 else 0x2000
scr = send.read_memory(p, page, 8192, 5); want = raw[last * 8192:(last + 1) * 8192]
bad = sum(1 for i in range(8192) if scr[i] != want[i] and (i & 0x7F) < 0x78)
ok = n == a.frames and not stopped and bad == 0
print("%s %d frames in %.2f s, give-ups %d, late %d, stopped %d, last frame %d differ" % (
    "PASS" if ok else "FAIL", n, time.time() - t0, giveups, late, stopped, bad))
sys.exit(0 if ok else 1)
