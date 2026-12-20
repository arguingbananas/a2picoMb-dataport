"""Play a clip from the data port card with dpplay2: flips at the vertical blank.

Uploads dpplay2.bin, plays FRAMES frames, each shown for 6 + EXTRA fields (6 = 10 fps), times the
run, reads the card's underrun count, the vsync give-ups and the last frame back (holes excepted:
the player puts MARK there). With --record, the grabber records it; then
  CLIP=CLIP.bin python3 PATH/tools/score_recording.py OUT.mkv
  (from an a2kit checkout) python3 PATH/tools/dpplay2_run.py --port /dev/ttyS0 --clip CLIP.bin [--frames N] [--extra 0] [--record OUT.mkv]
"""
import argparse, os, subprocess, sys, time
sys.path.insert(0, os.path.join(os.getcwd(), "tools"))
import send

HERE = os.path.dirname(os.path.abspath(__file__))
COPY_CYCLES, CPU_HZ = 84320, 1.0205e6
ap = argparse.ArgumentParser()
ap.add_argument("--port", required=True)
ap.add_argument("--frames", type=int, help="frames to play (default: the whole clip; more loops it)")
ap.add_argument("--extra", type=int, default=0, help="more fields per frame (0: 6 fields = 10 fps)")
ap.add_argument("--record")
ap.add_argument("--clip", required=True, help="the clip the card holds, as raw hi-res pages (a2pc.py --raw), to check the last frame")
a = ap.parse_args()
clip = open(os.path.expanduser(a.clip), "rb").read()
nf = len(clip) // 8192
if a.frames is None:
    a.frames = nf
if a.frames < 1:
    ap.error("no frames to play")
fps = 60.0 / (6 + a.extra)
code = open(os.path.join(HERE, "dpplay2.bin"), "rb").read()

rec = None
if a.record:
    rec = subprocess.Popen(["ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "v4l2", "-input_format", "yuyv422",
                            "-video_size", "720x480", "-i", "/dev/video0", "-t", str(a.frames / fps + 12),
                            "-c:v", "ffv1", "-y", a.record])
    time.sleep(2)
port = send.open_port(a.port, 115200)
s = send.Sender(port, retries=5)
s.send_blob(bytes([a.frames & 0xFF, a.frames >> 8, a.extra]), 0x6440)
s.send_blob(code, 0x6000)
s.finish(0x6000)
t0 = time.time()
port.timeout = 0.2
done = None
while time.time() - t0 < a.frames / fps + 30:
    try:
        r = send.read_memory(port, 0x6400, 8, 1)
        if r[7] == 0xA5:
            done = time.time() - t0
            break
    except IOError:
        pass
port.timeout = 2.0
if done is None:
    sys.exit("no answer from the receiver after %.0f s" % (time.time() - t0))
if r[6] == 3:
    sys.exit("the card has no clip for this player: upload the .a2pc clip with dpload.py (a .a2pd clip is for dpplayd)")
n, under, giveups = r[0] | r[1] << 8, r[2] | r[3] << 8, r[4]
last = (a.frames - 1) % nf
page = 0x4000 if (a.frames - 1) % 2 == 0 else 0x2000
screen = send.read_memory(port, page, 8192, 5)
want = clip[last * 8192:(last + 1) * 8192]
bad = sum(1 for i, (x, y) in enumerate(zip(screen, want)) if x != y and not (0x78 <= (i & 0x7F) < 0x80))
print("%d frames in %.2f s = %.2f fps (asked ~%.2f: %d fields a frame); card underruns %d; vsync give-ups %d" % (
    n, done, n / done, fps, 6 + a.extra, under, giveups))
print("last frame (%d, page $%04X): %d of 7680 shown bytes differ" % (last, page, bad))
if rec:
    rec.wait()
    print("recorded:", a.record)
