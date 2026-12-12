"""a2pd.py: hi-res clips for the Apple II to decode itself (a2pc version 2).

Frame k is drawn into the hidden page, which holds frame k-2 (pages alternate), so each frame is coded
as the bytes that differ from frame k-2 (zeros before frame 0 and 1), in tokens a 6502 applies fast:
  $00 s        end of the frame, then a sync byte s = the frame number's low byte (the player checks it)
  $01-$7F n    the next n bytes are new screen bytes, at the current position
  $80-$FF      skip (t - $7F) bytes, 1-128
Runs never cover a screen-hole byte ($xx78-$xx7F, $xxF8-$xxFF): the player keeps its vsync marker
there. File: the a2pc header (version 2) + the frames' tokens; the card checks the CRC.

  python3 a2pd.py RAW.bin OUT.a2pc      (RAW: 8 KB hi-res pages, as a2pc.py --raw writes them)
  python3 a2pd.py --check OUT.a2pc RAW.bin
"""
import struct, sys, zlib

MAGIC, VERSION = b"A2PC", 2
HEADER = struct.Struct("<4sBBHII")
FRAME = 8192


def hole(i):
    return (i & 0x7F) >= 0x78


def encode_frame(prev, cur, merge=3):
    """Tokens that turn prev into cur. Gaps of up to `merge` unchanged bytes inside a run are sent
    as literals (cheaper than a skip token), but never across a hole."""
    out = bytearray()
    i = pos = 0
    while i < FRAME:
        if cur[i] == prev[i] or hole(i):
            i += 1
            continue
        j = i + 1                                  # extend the run
        while j < FRAME and not hole(j):
            if cur[j] != prev[j]:
                j += 1
                continue
            k = j
            while k < FRAME and k - j < merge and not hole(k) and cur[k] == prev[k]:
                k += 1
            if k < FRAME and k - j < merge and not hole(k) and cur[k] != prev[k]:
                j = k + 1
                continue
            break
        gap = i - pos
        while gap > 0:
            s = min(gap, 128)
            out.append(0x7F + s)
            gap -= s
        n = j - i
        p = i
        while n > 0:
            m = min(n, 127)
            out.append(m)
            out.extend(cur[p:p + m])
            p += m
            n -= m
        pos = i = j
    return out


def decode_frame(page, data, pos):
    i = 0
    while True:
        t = data[pos]; pos += 1
        if t == 0:
            return pos + 1                         # (the sync byte)
        if t >= 0x80:
            i += t - 0x7F
        else:
            page[i:i + t] = data[pos:pos + t]
            pos += t
            i += t


def encode(raw):
    n = len(raw) // FRAME
    frames = [raw[k * FRAME:(k + 1) * FRAME] for k in range(n)]
    zero = bytes(FRAME)
    payload = bytearray()
    for k in range(n):
        payload += encode_frame(frames[k - 2] if k >= 2 else zero, frames[k]) + bytes([0, k & 0xFF])
    return HEADER.pack(MAGIC, VERSION, 0, n, len(payload), zlib.crc32(payload)) + bytes(payload)


def check(blob, raw):
    magic, ver, _, n, length, crc = HEADER.unpack_from(blob)
    payload = blob[HEADER.size:HEADER.size + length]
    assert magic == MAGIC and ver == VERSION and zlib.crc32(payload) == crc
    pages = [bytearray(FRAME), bytearray(FRAME)]
    pos = bad = 0
    for k in range(n):
        pos = decode_frame(pages[k % 2], payload, pos)
        want = raw[k * FRAME:(k + 1) * FRAME]
        bad += any(pages[k % 2][i] != want[i] for i in range(FRAME) if not hole(i))
    return n, bad, pos == length


if __name__ == "__main__":
    if sys.argv[1] == "--check":
        blob, raw = open(sys.argv[2], "rb").read(), open(sys.argv[3], "rb").read()
        n, bad, used = check(blob, raw)
        print("%d frames, %d wrong (outside the holes), whole payload used: %s" % (n, bad, used))
        sys.exit(1 if bad or not used else 0)
    raw = open(sys.argv[1], "rb").read()
    blob = encode(raw)
    open(sys.argv[2], "wb").write(blob)
    print("%s: %d frames, %d bytes (%.1f%% of the raw pages)" % (sys.argv[2], len(raw) // FRAME, len(blob), 100.0 * len(blob) / len(raw)))
