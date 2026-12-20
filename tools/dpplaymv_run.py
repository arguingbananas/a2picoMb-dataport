"""Play the music video: the gull clip from the card (combined Mockingboard + data port firmware) with the
mvtrack music on the Mockingboard, and record it: grabber video + the card's USB audio, muxed into one file.

The card must already hold the clip (dpload.py). From an a2kit checkout:
  python3 PATH/tools/dpplaymv_run.py --port /dev/ttyS0 --clip clip.bin --out DIR [--player dpplayd]
Writes DIR/video.mkv (grabber, lossless), DIR/audio.wav (USB), DIR/musicvideo.mkv (both) and prints the
player's results and the last-frame check, like dpplay2_run.py.
"""
import argparse, os, subprocess, sys, time
sys.path.insert(0, os.path.join(os.getcwd(), "tools"))
import send

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import mvtrack


def pipewire_source():
    """The card's USB audio, as PipeWire names it (Linux), or None."""
    out = subprocess.run(["pactl", "list", "short", "sources"], capture_output=True, text=True).stdout
    return next((l.split()[1] for l in out.splitlines() if "A2PicoMb" in l and "monitor" not in l), None)


ap = argparse.ArgumentParser()
ap.add_argument("--port", required=True)
ap.add_argument("--frames", type=int, help="frames to play (default: the whole clip)")
ap.add_argument("--clip", required=True, help="the clip the card holds, as raw hi-res pages, to check the last frame")
ap.add_argument("--out", required=True)
ap.add_argument("--alsa", metavar="DEVICE", help="record the sound straight from this ALSA device instead of through PipeWire, "
                "which can drop bits of it, e.g. hw:CARD=NAME (arecord -l lists them; nothing else may be using it)")
ap.add_argument("--player", default="dpplaymv", choices=["dpplaymv", "dpplayd"],
                help="dpplaymv: the card decodes (window); dpplayd: the Apple II decodes (stream; load the .a2pd clip)")
a = ap.parse_args()
os.makedirs(a.out, exist_ok=True)
clip = open(os.path.expanduser(a.clip), "rb").read()
nf = len(clip) // 8192
if a.frames is None:
    a.frames = nf
if a.frames < 1 or (a.player == "dpplayd" and a.frames > nf):
    ap.error("--frames must be 1 to %d, the clip's length (only dpplaymv can loop it)" % nf)
if a.alsa:
    record = ["arecord", "-q", "-D", a.alsa, "-f", "S16_LE", "-r", "48000", "-c", "2"]
else:
    src = pipewire_source()
    if not src:
        sys.exit("no A2PicoMb audio source in PipeWire (is the USB-DEV firmware on the card, and its USB connected?)")
    record = ["pw-record", "--target", src]
code = open(os.path.join(HERE, a.player + ".bin"), "rb").read()
trk, busiest = mvtrack.track(a.frames)
assert len(code) <= 0x400 and 0x6800 + len(trk) <= 0xA000
secs = a.frames / 10.0 + 8

vid = os.path.join(a.out, "video.mkv"); wav = os.path.join(a.out, "audio.wav")
rec_v = subprocess.Popen(["ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "v4l2", "-input_format", "yuyv422",
                          "-video_size", "720x480", "-i", "/dev/video0", "-t", str(secs), "-c:v", "ffv1", "-y", vid])
rec_a = None
done = None
cut = False                                         # did the sound recorder stop by itself?
try:
    rec_a = subprocess.Popen(record + [wav])
    time.sleep(2)
    if rec_a.poll() is not None:
        sys.exit("%s stopped at once: no sound recorded, nothing played" % record[0])
    port = send.open_port(a.port, 115200)
    s = send.Sender(port, retries=5)
    s.send_blob(trk, 0x6800)
    s.send_blob(bytes([a.frames & 0xFF, a.frames >> 8, 0]), 0x6440)
    s.send_blob(code, 0x6000)
    s.finish(0x6000)
    t0 = time.time()
    port.timeout = 0.2
    while time.time() - t0 < a.frames / 10.0 + 30:
        try:
            r = send.read_memory(port, 0x6400, 8, 1)
            if r[7] == 0xA5:
                done = time.time() - t0
                break
        except IOError:
            pass
    port.timeout = 2.0
    rec_v.wait()
except BaseException:
    rec_v.terminate()
    raise
finally:
    if rec_a:                                       # it records until it is told to stop
        cut = rec_a.poll() is not None
        rec_a.send_signal(2)
        rec_a.wait()
if done is None:
    sys.exit("no answer from the receiver after %.0f s" % (time.time() - t0))
n, under, giveups = r[0] | r[1] << 8, r[2] | r[3] << 8, r[4]
late = "%d" % r[5] if a.player == "dpplayd" else "not counted"
stopped = r[6]
if stopped == 3:
    sys.exit("the card has no clip for this player: upload the .a2pc clip with dpload.py (a .a2pd clip is for dpplayd)")
if stopped:
    print("STOPPED EARLY: %s" % {1: "a run went past the page", 2: "a frame's sync byte was wrong"}.get(stopped, stopped))
last = (a.frames - 1) % nf
page = 0x4000 if (a.frames - 1) % 2 == 0 else 0x2000
screen = send.read_memory(port, page, 8192, 5)
want = clip[last * 8192:(last + 1) * 8192]
bad = sum(1 for i, (x, y) in enumerate(zip(screen, want)) if x != y and not (0x78 <= (i & 0x7F) < 0x80))
print("%s: %d frames in %.2f s = %.2f fps; card underruns %d; vsync give-ups %d; late frames %s; track %d bytes, busiest frame %d writes" % (
    a.player, n, done, n / done, under, giveups, late, len(trk), busiest))
print("last frame (%d, page $%04X): %d of 7680 shown bytes differ" % (last, page, bad))
if cut:
    sys.exit("%s stopped during the play: %s is cut short, so no music video was made" % (record[0], wav))
mv = os.path.join(a.out, "musicvideo.mkv")
subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-i", vid, "-i", wav, "-map", "0:v", "-map", "1:a",
                "-c:v", "libx264", "-crf", "18", "-pix_fmt", "yuv420p", "-c:a", "aac", "-b:a", "192k", "-shortest", "-y", mv], check=True)
print("music video:", mv)
