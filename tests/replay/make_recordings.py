"""Make the replay test's recordings: AY register writes with the 6502 cycle each was made in.

    python3 tests/replay/make_recordings.py            # writes tests/replay/*.mbw

The recordings are the replay test's input (tests/host/test_replay.c) and are committed; this script
documents how they were made and makes them again byte for byte. All three pieces are original.

- tune.mbw:    a short tune, both chips, written the way a simple player writes: only the registers
               that change, at each note (mbtune.py's piece, 12.6 s).
- groove.mbw:  a 60 Hz interrupt-driven player, as most Mockingboard music is: every frame it writes
               the registers that changed. Vibrato, a hardware-envelope bass in four envelope
               shapes, noise drums with one-shot envelopes, a sweep through every noise period, fast
               arpeggios, mixer changes (8 s).
- samples.mbw: sample playback through the volume registers, a write every 128 cycles (a2kit's
               sound rate): a drum loop on the left chip, a sine sweep on the right, and a reset of
               the right chip in the middle (1.6 s).

File format (little-endian): "MBW1", then one record per write: the cycles since the previous record
(a LEB128 varint), a byte with the chip in bit 4 and the register in bits 0-3 (bit 7 set: reset
the chip through ORB instead, no value byte), and the value.

SPDX-License-Identifier: MIT
"""
import math
import os

CLOCK = 1022727              # Apple II PHI0, Hz (the AY on a Mockingboard runs from it)
WRITE_CYCLES = 40            # one AY write: 6 stores (LDA #, STA abs) plus a little
HERE = os.path.dirname(os.path.abspath(__file__))
NOTE = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}


def freq(name):
    n, rest = NOTE[name[0]], name[1:]
    if rest[0] == "#":
        n, rest = n + 1, rest[1:]
    elif rest[0] == "b":
        n, rest = n - 1, rest[1:]
    return 440.0 * 2 ** ((12 * (int(rest) + 1) + n - 69) / 12)


def period(name, cents=0.0):
    return max(1, min(0xFFF, round(CLOCK / (16 * freq(name) * 2 ** (cents / 1200)))))


class Rec:
    def __init__(self):
        self.ev = []         # (cycle, chip, reg, value); reg None = reset
        self.t = 0

    def write(self, chip, reg, value):
        self.ev.append((self.t, chip, reg, value & 0xFF))
        self.t += WRITE_CYCLES

    def reset(self, chip):
        self.ev.append((self.t, chip, None, 0))
        self.t += 12

    def wait_until(self, cycle):
        self.t = max(self.t, int(cycle))

    def save(self, name):
        out = bytearray(b"MBW1")
        last = 0
        for t, chip, reg, value in self.ev:
            d = t - last
            last = t
            while True:
                b = d & 0x7F
                d >>= 7
                out.append(b | (0x80 if d else 0))
                if not d:
                    break
            if reg is None:
                out.append(0x80 | chip << 4)
            else:
                out += bytes((chip << 4 | reg, value))
        with open(os.path.join(HERE, name), "wb") as f:
            f.write(out)
        print("%s: %d writes, %.1f s, %d bytes" % (name, len(self.ev), self.t / CLOCK, len(out)))


def tune():
    """mbtune.py's piece: I-vi-IV-V in C, 4 bars twice, ending on C; a step every 0.19 s."""
    chords = [("C3", ["C4", "E4", "G4"]), ("A2", ["A3", "C4", "E4"]),
              ("F2", ["F3", "A3", "C4"]), ("G2", ["G3", "B3", "D4"])]
    melody = [["E5", None, "G5", "E5", "D5", None, "C5", None],
              ["E5", None, "A5", "G5", "E5", None, "C5", "D5"],
              ["F5", None, "A5", "C6", "A5", None, "F5", "G5"],
              ["G5", None, "B5", "D6", "B5", "A5", "G5", None],
              ["E5", "G5", "C6", None, "B5", "G5", "E5", None],
              ["C5", "E5", "A5", None, "G5", "E5", "C5", "E5"],
              ["F5", "A5", "C6", "A5", "G5", "F5", "E5", "D5"],
              ["D5", "G5", "B5", "D6", None, "B5", "G5", "D5"]]
    harmony = ["G4", "A4", "A4", "B4", "G4", "E4", "A4", "B4"]
    r = Rec()
    for chip in (0, 1):
        r.reset(chip)
        r.write(chip, 7, 0x3C)
        for reg in (8, 9, 10):
            r.write(chip, reg, 0)
    step = round(0.19 * CLOCK)
    start = r.t
    n = 0
    for bar in range(8):
        bass, arp = chords[bar % 4]
        for i in range(8):
            r.wait_until(start + n * step)
            n += 1
            w = {}
            m = melody[bar][i]
            if m:
                p = period(m)
                w[(0, 0)], w[(0, 1)], w[(0, 8)] = p & 0xFF, p >> 8, 13
            else:
                w[(0, 8)] = 10
            if i == 0:
                p = period(harmony[bar])
                w[(0, 2)], w[(0, 3)], w[(0, 9)] = p & 0xFF, p >> 8, 9
            if i in (0, 4):
                p = period(bass if i == 0 else bass[:-1] + str(int(bass[-1]) + 1))
                w[(1, 0)], w[(1, 1)], w[(1, 8)] = p & 0xFF, p >> 8, 13
            elif i in (2, 6):
                w[(1, 8)] = 9
            p = period(arp[i % 3])
            w[(1, 2)], w[(1, 3)], w[(1, 9)] = p & 0xFF, p >> 8, (8 if i % 2 else 10)
            for (chip, reg), v in sorted(w.items()):
                r.write(chip, reg, v)
    r.wait_until(start + n * step)
    p = {k: period(x) for k, x in (("m", "C5"), ("h", "E4"), ("b", "C3"), ("a", "G4"))}
    for (chip, reg), v in sorted({(0, 0): p["m"] & 0xFF, (0, 1): p["m"] >> 8, (0, 8): 13,
                                  (0, 2): p["h"] & 0xFF, (0, 3): p["h"] >> 8, (0, 9): 10,
                                  (1, 0): p["b"] & 0xFF, (1, 1): p["b"] >> 8, (1, 8): 13,
                                  (1, 2): p["a"] & 0xFF, (1, 3): p["a"] >> 8, (1, 9): 10}.items()):
        r.write(chip, reg, v)
    r.wait_until(r.t + round(1.2 * CLOCK))
    for chip in (0, 1):
        for reg in (8, 9, 10):
            r.write(chip, reg, 0)
    r.wait_until(r.t + round(0.1 * CLOCK))
    r.save("tune.mbw")


def groove():
    """A 60 Hz frame player. Left: lead with vibrato (A), envelope bass (B), hi-hat noise (C).
    Right: kick (A, pitch drop), snare (B, noise + one-shot envelope), arpeggio (C)."""
    frame = CLOCK / 60
    lead = ["A4", None, "C5", "E5", None, "D5", "C5", None, "G4", None, "B4", "D5", None, "C5", "B4", None]
    roots = ["A2", "A2", "F2", "F2", "C3", "C3", "G2", "G2"]
    chords = [["A4", "C5", "E5"], ["F4", "A4", "C5"], ["C5", "E5", "G5"], ["G4", "B4", "D5"]]
    r = Rec()
    for chip in (0, 1):
        r.reset(chip)
    regs = [[None] * 14 for _ in range(2)]
    lead_vol = 0
    lead_note = None
    lead_age = 0
    kick_age = snare_age = hat_age = 99
    for f in range(8 * 60):
        r.wait_until(f * frame)
        step, sub = divmod(f, 15)                 # eighth notes at 120 bpm: 15 frames each
        new = [[None] * 14 for _ in range(2)]
        # lead (left A): a note every other eighth, vibrato after 10 frames, decaying volume
        if sub == 0:
            n = lead[step % 16]
            if n:
                lead_note, lead_vol, lead_age = n, 14, 0
        if lead_note:
            cents = 18 * math.sin(2 * math.pi * 6 * (lead_age / 60)) if lead_age > 10 else 0
            p = period(lead_note, cents)
            new[0][0], new[0][1] = p & 0xFF, p >> 8
            new[0][8] = max(0, lead_vol - lead_age // 8)
            lead_age += 1
        # bass (left B): the hardware envelope as the oscillator (a repeating shape), tone off
        root = roots[(step // 4) % 8]
        ep = max(1, round(CLOCK / (256 * freq(root))))
        new[0][11], new[0][12] = ep & 0xFF, ep >> 8
        new[0][9] = 0x10
        new[0][13] = (0x08, 0x0A, 0x0C, 0x0E)[(step // 8) % 4]   # a new shape each bar (restarts it)
        # hi-hat (left C): noise, every eighth, short; in the last second a noise sweep instead,
        # through every noise period from 31 down
        if f >= 7 * 60:
            new[0][10] = 11
            new[0][6] = 31 - (f - 7 * 60) * 31 // 60
        else:
            hat_age = 0 if sub in (0, 8) else hat_age + 1
            new[0][10] = max(0, 9 - 3 * hat_age)
            new[0][6] = 1 if step % 2 else 3
        # left mixer: tone A on, tone B off (envelope only), noise C on
        new[0][7] = 0b11_011_110
        # kick (right A) on beats 1 and 3, snare (right B) on 2 and 4
        if sub == 0 and step % 4 == 0:
            kick_age = 0
        if sub == 0 and step % 4 == 2:
            snare_age = 0
        if kick_age < 8:
            p = 0x100 << (kick_age // 2)           # down to period $800 (31 Hz): all 12 bits
            new[1][0], new[1][1] = p & 0xFF, p >> 8
            new[1][8] = max(0, 15 - 2 * kick_age)
            kick_age += 1
        else:
            new[1][8] = 0
        if snare_age == 0:
            new[1][6] = 8
            new[1][11], new[1][12] = 0x00, 0x08    # envelope period $0800, about 0.13 s down
            new[1][13] = 0x00                       # one-shot decay: writing R13 restarts it
            new[1][9] = 0x10
        snare_age += 1
        if snare_age > 10:
            new[1][9] = 0
        # arpeggio (right C): a chord note every 2 frames
        ch = chords[(step // 4) % 4]
        p = period(ch[(f // 2) % 3])
        new[1][4], new[1][5] = p & 0xFF, p >> 8
        new[1][10] = 9 if (f % 2) == 0 else 7
        # right mixer: tone A, noise B, tone C; noise A too for the kick's click in its first frames
        new[1][7] = 0b11_101_010 if kick_age > 2 else 0b11_100_010
        # the player: only what changed, registers in order, R13 whenever it was set this frame
        for chip in (0, 1):
            for reg in range(14):
                v = new[chip][reg]
                if v is None:
                    continue
                if v != regs[chip][reg] or (reg == 13 and chip == 1):
                    r.write(chip, reg, v)
                    regs[chip][reg] = v
    r.wait_until(8 * 60 * frame)
    for chip in (0, 1):
        for reg in (8, 9, 10):
            r.write(chip, reg, 0)
    r.wait_until(r.t + round(0.1 * CLOCK))
    r.save("groove.mbw")


# AY volume levels (the datasheet's log steps, relative), to turn a sample into the nearest level
LEVEL = [0.0] + [10 ** ((v - 15) * 1.5 / 20) for v in range(1, 16)]


def level(x):
    """x in 0..1 -> the AY volume whose output is nearest."""
    return min(range(16), key=lambda v: abs(LEVEL[v] - x))


def samples():
    rate_cycles = 128
    rate = CLOCK / rate_cycles
    n = int(1.6 * rate)
    r = Rec()
    for chip in (0, 1):
        r.reset(chip)
        r.write(chip, 7, 0x3F)               # tone and noise off on all three: volume = output
        r.write(chip, 8, 0)
    start = r.t
    seed = 0x1234
    for i in range(n):
        t = i / rate
        # left: kick on 0 and 0.4 s, snare on 0.2 and 0.6 s, repeating every 0.8 s
        tb = t % 0.4
        if (t % 0.8) < 0.4:
            env = math.exp(-tb * 18)
            x = 0.5 + 0.5 * env * math.sin(2 * math.pi * (60 * tb + 120 * (1 - math.exp(-tb * 30)) / 30))
        else:
            seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF
            env = math.exp(-tb * 25)
            x = 0.5 + 0.5 * env * ((seed >> 16) / 32768.0 * 2 - 1)
        # right: a sine sweeping 200 Hz -> 2 kHz
        ph = 2 * math.pi * (200 * t + (1800 / 1.6) * t * t / 2)
        y = 0.5 + 0.45 * math.sin(ph)
        r.wait_until(start + i * rate_cycles)
        # the two writes of a sample can't be made in the same instant: right first, then left
        if i == n // 2:
            r.reset(1)                        # the right chip reset mid-stream, then set up again
            r.write(1, 7, 0x3F)
        r.write(1, 8, level(y))
        r.write(0, 8, level(x))
    r.wait_until(r.t + round(0.05 * CLOCK))
    for chip in (0, 1):
        r.write(chip, 8, 0)
    r.wait_until(r.t + round(0.1 * CLOCK))
    r.save("samples.mbw")


if __name__ == "__main__":
    tune()
    groove()
    samples()
