"""mvtrack.py: the music for dpplaymv, as one entry of AY register writes per video frame (10 fps).

The tune is the original I-vi-IV-V piece from mbtune.py, arranged for the 319-frame gull clip:
  frames   0- 31  intro: bass and arpeggio (C, Am)
  frames  32-159  the tune: melody + harmony on the left AY, bass + arpeggio on the right
  frames 160-287  again, with the arpeggio twice as fast
  frames 288-318  the last chord (C major on all four voices), fading out
An eighth note lasts 2 frames (200 ms). Only registers that change are written.

  python3 mvtrack.py [--frames 319] [--out track.bin]     (prints the size and the busiest frame)
"""
import argparse

AY_CLOCK = 1023000
NOTE = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}
LEFT, RIGHT = 0x00, 0x80


def period(name):
    n, rest = NOTE[name[0]], name[1:]
    if rest[0] == "#":
        n, rest = n + 1, rest[1:]
    elif rest[0] == "b":
        n, rest = n - 1, rest[1:]
    midi = 12 * (int(rest) + 1) + n
    f = 440.0 * 2 ** ((midi - 69) / 12)
    return max(1, min(0xFFF, round(AY_CLOCK / (16 * f))))


CHORDS = [("C3", ["C4", "E4", "G4"]), ("A2", ["A3", "C4", "E4"]),
          ("F2", ["F3", "A3", "C4"]), ("G2", ["G3", "B3", "D4"])]
MELODY = [
    ["E5", None, "G5", "E5", "D5", None, "C5", None],
    ["E5", None, "A5", "G5", "E5", None, "C5", "D5"],
    ["F5", None, "A5", "C6", "A5", None, "F5", "G5"],
    ["G5", None, "B5", "D6", "B5", "A5", "G5", None],
    ["E5", "G5", "C6", None, "B5", "G5", "E5", None],
    ["C5", "E5", "A5", None, "G5", "E5", "C5", "E5"],
    ["F5", "A5", "C6", "A5", "G5", "F5", "E5", "D5"],
    ["D5", "G5", "B5", "D6", None, "B5", "G5", "D5"],
]
HARMONY = ["G4", "A4", "A4", "B4", "G4", "E4", "A4", "B4"]


def up(note):
    return note[:-1] + str(int(note[-1]) + 1)


def frames(total):
    """Yield, per frame, the wanted register values: {(chip, reg): value}."""
    def tone(st, chip, ch, note):
        p = period(note)
        st[(chip, 2 * ch)] = p & 0xFF
        st[(chip, 2 * ch + 1)] = p >> 8

    st = {(LEFT, 7): 0x3C, (RIGHT, 7): 0x3C}          # tones A and B on each AY; C and noise off
    for chip in (LEFT, RIGHT):
        for r in (8, 9, 10):
            st[(chip, r)] = 0
    out = []

    def bar(b, melody, fast):
        bass, arp = CHORDS[b % 4]
        for e in range(8):                                # eighths
            for f in range(2):                            # 2 frames each
                if melody:
                    m = MELODY[b][e]
                    if m and f == 0:
                        tone(st, LEFT, 0, m)
                        st[(LEFT, 8)] = 13
                    else:
                        st[(LEFT, 8)] = max(7, st[(LEFT, 8)] - 1)
                    if e == 0 and f == 0:
                        tone(st, LEFT, 1, HARMONY[b])
                        st[(LEFT, 9)] = 9
                if f == 0 and e in (0, 4):                # bass on 1 and 3, the octave on 3
                    tone(st, RIGHT, 0, bass if e == 0 else up(bass))
                    st[(RIGHT, 8)] = 13
                elif f == 0 and e in (2, 6):
                    st[(RIGHT, 8)] = 9
                step = 2 * e + f if fast else e           # arpeggio: every frame, or every eighth
                if fast or f == 0:
                    tone(st, RIGHT, 1, arp[step % 3])
                    st[(RIGHT, 9)] = 10
                else:
                    st[(RIGHT, 9)] = 8
                out.append(dict(st))

    for b in range(2):
        bar(b, False, False)
    for b in range(8):
        bar(b, True, False)
    for b in range(8):
        bar(b, True, True)
    tone(st, LEFT, 0, "C5"); tone(st, LEFT, 1, "E4"); tone(st, RIGHT, 0, "C3"); tone(st, RIGHT, 1, "G4")
    left = total - len(out)
    for k in range(max(0, left)):
        v = max(0, 13 - (13 * k) // max(1, left - 1))
        for chip in (LEFT, RIGHT):
            st[(chip, 8)] = v
            st[(chip, 9)] = max(0, v - 2)
        out.append(dict(st))
    return out[:total]


def track(total):
    data, prev, busiest = bytearray(), {}, 0
    for st in frames(total):
        writes = [(k, v) for k, v in sorted(st.items(), key=lambda kv: (kv[0][1] != 7, kv[0])) if prev.get(k) != v]
        busiest = max(busiest, len(writes))
        data.append(len(writes))
        for (chip, reg), v in writes:
            data.extend((chip | reg, v))
        prev = dict(st)
    return bytes(data), busiest


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--frames", type=int, default=319)
    ap.add_argument("--out", default="track.bin")
    a = ap.parse_args()
    data, busiest = track(a.frames)
    open(a.out, "wb").write(data)
    print("%s: %d frames, %d bytes ($6800-$%04X), at most %d writes in a frame" % (a.out, a.frames, len(data), 0x6800 + len(data) - 1, busiest))
