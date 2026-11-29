"""a2pc: the clip format for the a2pico data port.

A clip is a run of hi-res pages (8,192 bytes each, $2000-$3FFF order). Each frame is stored as
its XOR with the frame before (the first with an all-zero page), run-length coded:
  token t < 0x80:  t + 1 literal bytes follow (1-128), XORed into the next bytes
  token t >= 0x80: skip t - 0x7F bytes (1-128) that don't change
Tokens cover each frame's 8,192 bytes exactly; frames follow each other with no separator.

File: "A2PC", version (1 byte = 1), flags (1 byte, 0), frames (u16), payload length (u32),
CRC-32 of the payload (u32, zlib's), then the payload. Little-endian.
"""
import struct, sys, zlib

FRAME = 8192
MAGIC = b"A2PC"
HEADER = struct.Struct("<4sBBHII")


def encode_frame(prev, cur):
    out = bytearray()
    x = bytes(a ^ b for a, b in zip(prev, cur))
    i = 0
    while i < FRAME:
        j = i
        while j < FRAME and x[j] == 0 and j - i < 128:
            j += 1
        if j > i:
            out.append(0x7F + (j - i))
            i = j
            continue
        j = i
        while j < FRAME and j - i < 128 and (x[j] != 0 or (j + 1 < FRAME and x[j + 1] != 0)):   # one zero inside a run is cheaper than a skip
            j += 1
        out.append(j - i - 1)
        out += x[i:j]
        i = j
    return bytes(out)


def decode_frame(prev, payload, pos):
    cur = bytearray(prev)
    i = 0
    while i < FRAME:
        t = payload[pos]; pos += 1
        if t >= 0x80:
            i += t - 0x7F
        else:
            n = t + 1
            for k in range(n):
                cur[i + k] ^= payload[pos + k]
            pos += n
            i += n
    if i != FRAME:
        raise ValueError("a frame's tokens cover %d bytes, not %d" % (i, FRAME))
    return bytes(cur), pos


def encode(raw):
    assert len(raw) % FRAME == 0
    n = len(raw) // FRAME
    prev, payload = bytes(FRAME), bytearray()
    for f in range(n):
        cur = raw[f * FRAME:(f + 1) * FRAME]
        payload += encode_frame(prev, cur)
        prev = cur
    return HEADER.pack(MAGIC, 1, 0, n, len(payload), zlib.crc32(payload)) + bytes(payload)


def decode(blob):
    magic, ver, flags, n, length, crc = HEADER.unpack_from(blob)
    if magic != MAGIC or ver != 1:
        raise ValueError("not an a2pc v1 clip")
    payload = blob[HEADER.size:HEADER.size + length]
    if len(payload) != length or zlib.crc32(payload) != crc:
        raise ValueError("bad length or CRC")
    prev, pos, out = bytes(FRAME), 0, bytearray()
    for f in range(n):
        prev, pos = decode_frame(prev, payload, pos)
        out += prev
    if pos != length:
        raise ValueError("payload has %d bytes left over" % (length - pos))
    return bytes(out)


if __name__ == "__main__":
    raw = open(sys.argv[1], "rb").read()
    blob = encode(raw)
    assert decode(blob) == raw, "round trip failed"
    if len(sys.argv) > 2:
        open(sys.argv[2], "wb").write(blob)
    print("%s: %d frames, %d bytes raw -> %d bytes (%.1f:1), round trip OK" % (
        sys.argv[1], len(raw) // FRAME, len(raw), len(blob), len(raw) / len(blob)))
