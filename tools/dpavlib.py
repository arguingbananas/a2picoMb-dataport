"""The stream dpav.s plays: hi-res pictures and sound in one. See dpav.s for how it takes it."""
CPU_HZ = 1020484
FIELDS = 8                          # a picture is shown for so many fields of 17,030 cycles
PASSES = 64 * 13 + 1                # samples a picture
BYTES = PASSES * 3 + 7680           # of the stream, a picture
FPS = CPU_HZ / (FIELDS * 17030)     # 7.49
RATE = FPS * PASSES                 # samples a second, 6,239
GAP = 36 / 164                      # of a sample between its two levels
SMOOTH = 0.06                       # what a big step of the second one counts as an error (by ear and measured)
MARK = 0x9B                         # dpav finds the vertical blank by it: no picture may have this byte
END = bytes(256)                    # after the last picture: the card counts whole pages


def lay_out(page, sound, number):
    """Picture 'number' (from 0; a hi-res page, 8192 bytes) and the sound while it is drawn: PASSES * 2 volume
    levels, 0-15, the first and the second of each sample in turn. Between the two goes the register the second
    one is for: the two channels take turns. The picture is shown when that sound has been heard."""
    assert len(page) == 8192 and len(sound) == PASSES * 2 and max(sound) < 16
    page = bytes(page).replace(bytes([MARK]), bytes([MARK ^ 0x40]))    # (one dot of seven)
    out, i = bytearray(), 0

    def sample():
        nonlocal i
        out.extend((sound[2 * i], 8 if (number * PASSES + i) % 2 else 9, sound[2 * i + 1]))
        i += 1

    for half in range(0, 8192, 128):
        for at in range(half, half + 120, 10):          # (the last 8 of each 128 are never shown)
            sample()
            out += page[at:at + 10]
        sample()
    sample()
    return bytes(out)


def two_levels(want, table, gap=GAP):
    """Sound (0 to 1) as pairs of volume settings, the first and the second of each sample in turn, on two
    channels that take turns to be first; the average of the two channels is the output. The second one
    changes gap of a sample later, and until then still puts out the first level of the sample before. The
    rest of each error goes into the next sample. table: what each setting puts out."""
    import numpy as np
    table = np.asarray(table, float)
    a, b = (x.ravel() for x in np.meshgrid(np.arange(16), np.arange(16), indexing="ij"))
    now, later = table[a], table[b]
    fixed = (now + (1 - gap) * later) / 2
    out, err, before = np.empty(2 * len(want), np.uint8), 0.0, 0.0
    for i, w in enumerate(want):
        w += err
        total = fixed + gap / 2 * before
        k = int((np.abs(total - w) + SMOOTH * np.abs(later - before)).argmin())    # a small step does less harm
        out[2 * i], out[2 * i + 1] = a[k], b[k]
        err = w - total[k]
        before = now[k]
    return out
