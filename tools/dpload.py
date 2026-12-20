"""Upload an a2pc clip to the data port card through the a2kit receiver.

Sends dpup.bin to $1000 once; then for each 32 KB of the clip: the chunk to $2000 (the
receiver's checked packets), and dpup in data mode, which passes it to the card ($C0n8). Then
commit: the card checks the length and CRC-32 and reports. The card keeps the clip in RAM until
power-off; dpplay2 then plays it.
  (from an a2kit checkout) python3 PATH/tools/dpload.py --port /dev/ttyS0 CLIP.a2pc
"""
import argparse, os, struct, sys, time
sys.path.insert(0, os.path.join(os.getcwd(), "tools"))
import send

HERE = os.path.dirname(os.path.abspath(__file__))
CODE, PARAMS, RES, CHUNK, CHUNK_MAX = 0x1000, 0x11E0, 0x11F0, 0x2000, 32768
STATUS = {0: "no clip", 1: "receiving", 2: "checking", 3: "clip OK", 4: "clip BAD", 5: "upload too big"}


def run(port, mode, length=0):
    s = send.Sender(port, retries=5)
    s.send_blob(bytes([mode, length & 0xFF, length >> 8]), PARAMS)
    s.finish(CODE)
    for _ in range(50):                     # the relay takes up to ~0.85 s
        time.sleep(0.1)
        try:
            r = send.read_memory(port, RES, 8, 2)
        except IOError:
            continue
        if r[7] == 0xA5:
            return r[0], r[1] | r[2] << 8 | r[3] << 16, r[4] | r[5] << 8
    raise IOError("the relay didn't finish (mode %d)" % mode)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", required=True)
    ap.add_argument("clip")
    a = ap.parse_args()
    blob = open(a.clip, "rb").read()
    frames = struct.unpack_from("<H", blob, 6)[0]
    port = send.open_port(a.port, 115200)
    t0 = time.time()
    s = send.Sender(port, retries=5)
    s.send_blob(open(os.path.join(HERE, "dpup.bin"), "rb").read(), CODE)
    st, n, _ = run(port, 1)
    if st != 1:
        sys.exit("the card didn't start receiving (status %d: %s); is a card with the data port firmware (USB-DEV-DP) in the slot?" % (st, STATUS.get(st, "?")))
    for k in range(0, len(blob), CHUNK_MAX):
        part = blob[k:k + CHUNK_MAX]
        s = send.Sender(port, retries=5)
        s.send_blob(part, CHUNK)
        st, n, _ = run(port, 2, len(part))
        print("  %6d / %d bytes on the card (%s)" % (n, len(blob), STATUS.get(st, "?")), flush=True)
        if st != 1 or n != k + len(part):
            sys.exit("upload went wrong: status %d, the card has %d bytes, expected %d" % (st, n, k + len(part)))
    st, n, fr = run(port, 3)
    if st == 2:
        st, n, fr = run(port, 0)
    print("%s: %d bytes in %.1f s; card: %s, %d frames (file says %d)" % (
        a.clip, len(blob), time.time() - t0, STATUS.get(st, "?"), fr, frames))
    sys.exit(0 if st == 3 and fr == frames else 1)


main()
