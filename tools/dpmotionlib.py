"""The stream dpmotion.s plays: sound, and only the bytes of the picture that changed, laid out in time.

A picture is drawn into the hidden page, which holds the picture before the one on the screen, so the changes
are worked out against that: runs, and single bytes scattered over a page. The 6502's time for each operation is known, so the plan puts a sample in every
PERIOD cycles, fills the time between with the picture's changes, and shows each picture in the earliest
vertical blank it can be ready for, taking the video's frame that belongs there: simple pictures come at up to
60 a second, busy ones less often, and all of them on time. A sample is up to a few cycles early or late, but
the plan knows when it plays, so the sound is worked out for that moment."""
import numpy as np

CPU_HZ = 1020484
FIELD = 17030                       # cycles
FPS = CPU_HZ / FIELD                # 59.92
RUN = 10                            # the most bytes a run copies
PUTS = 5                            # the most scattered bytes one operation places
MARK = 0x9B                         # dpmotion finds the vertical blank by it: no picture may have this byte
PUT = 5 * RUN + 16                  # the operations: their places in the code, + 1 (COPY is at 1)
WAIT = PUT + 8 * PUTS + 12
PAGE = WAIT + 18
SHOW = PAGE + 2 * RUN + 19
SOUND = SHOW + 6, SHOW + 59
T_RUN, T_PUT, T_PAGE, T_WAIT, T_SOUND, T_SHOW = 19, 15, 25 + 3 * RUN, 18, 67, 73     # cycles: a run and 10 a byte, scattered and 14 a byte, a wait and 5 Y
PERIOD = 208                        # cycles a sample
GAP = 34                            # between its two levels
OPEN, SHUT = 100, 4000              # cycles into the blank: when a SHOW may begin
STILL = 60                          # fields a still picture is shown before it is shown again
MAGIC = b"dpMn"                     # what every stream begins with
TAIL = bytes(512)                   # after the last picture: the card counts whole pages
SEEN = np.arange(8192) % 128 < 120


def clean(page):
    """A hi-res page as it will be on the screen: no MARK, and nothing in the bytes that are never shown"""
    a = np.frombuffer(bytes(page), np.uint8).copy()
    a[a == MARK] ^= 0x40            # (one dot of seven)
    a[~SEEN] = 0
    return a


def changes(old, new):
    """What to draw, a list of (page, runs, places): runs (start, end) to copy and single bytes to put, all within
    the page. One equal byte is copied through."""
    d = np.flatnonzero(old != new)
    if not len(d):
        return []
    cut = np.flatnonzero((np.diff(d) > 2) | (np.diff(d >> 7) != 0)) + 1
    first, last = np.r_[0, cut], np.r_[cut, len(d)]
    out, page, d = [], None, d.tolist()
    for i, j in zip(first.tolist(), last.tolist()):
        s, e = d[i], d[j - 1] + 1
        if s >> 8 != page:
            page = s >> 8
            out.append((page, [], []))
        if (j - i) * (14 + T_PUT / 4) < T_RUN + 10 * (e - s):
            out[-1][2].extend(x & 255 for x in d[i:j])
        else:
            out[-1][1].append((s & 255, (e - 1 & 255) + 1))
    return out


def least(todo):
    """About how many cycles drawing it takes, with no sound in between; not more"""
    return sum(T_PAGE + sum(T_RUN + 10 * (e - s) for s, e in rs) + 14 * len(p) for _, rs, p in todo)


class Line:
    """Time as the player spends it. samples: (cycle, where the first level goes in the stream)"""

    def __init__(self, period=PERIOD, sound=True):
        self.out, self.t, self.period, self.k, self.samples, self.sound = bytearray(MAGIC), 0, period, 0, [], sound

    def state(self):
        return len(self.out), self.t, self.k, len(self.samples)

    def back(self, st):
        n, self.t, self.k, m = st
        del self.out[n:], self.samples[m:]

    def left(self):
        """Cycles until the next sample is due"""
        return self.k * self.period + 50 - self.t if self.sound else 1 << 30

    def sample(self):
        self.samples.append((self.t, len(self.out) + 1))
        self.out += bytes((SOUND[self.k % 2], 0, 0))
        self.t += T_SOUND
        self.k += 1

    def wait(self, n):
        """About n cycles, 23 or more"""
        y = min(255, max(1, round((n - T_WAIT) / 5)))
        self.out += bytes((WAIT, y))
        self.t += T_WAIT + 5 * y

    def room(self, cost):
        """Play samples until something of this length fits before the next one (it may be 'cost' / 2 late)"""
        while self.left() < cost / 2:
            self.sample()

    def fits(self, start, each, most):
        """Play samples until a piece of most * each cycles or less fits before the next one; how many fit"""
        while True:
            n = min(most, (self.left() - start + each // 2) // each)
            if n >= min(2, most):
                return n
            self.sample()                                   # (a little early, or late by what was drawn before)

    def draw(self, todo, new, base, until):
        """Draw these changes; False as soon as it is past 'until'"""
        for page, rs, places in todo:
            self.room(T_PAGE)
            self.out += bytes((PAGE, base + page - 1))
            self.t += T_PAGE
            data = new[page * 256:page * 256 + 256].tobytes()
            for s, e in rs:
                while s < e:
                    n = self.fits(T_RUN, 10, min(RUN, e - s))
                    self.out += bytes((5 * (RUN - n) + 1, s + n)) + data[s:s + n]
                    self.t += T_RUN + 10 * n
                    s += n
            i = 0
            while i < len(places):
                n = self.fits(T_PUT, 14, min(PUTS, len(places) - i))
                self.out.append(PUT + 8 * (PUTS - n))
                for x in places[i:i + n]:
                    self.out += bytes((x + 1, data[x]))
                self.t += T_PUT + 14 * n
                i += n
            if self.t > until:
                return False
        return True

    def idle(self, until):
        while self.t < until:
            left = self.left()
            if left < 12:
                self.sample()
            else:
                self.wait(min(left, max(23, until - self.t)))


def plan(frame, fields, period=PERIOD, sound=True, pace=1):
    """Lay out a video of so many fields; frame(i) is its picture at field i (cleaned, 8192 bytes). Each
    picture stays for at least 'pace' fields. Returns the Line, and (field, cycle, picture) as they are shown."""
    pages = [np.zeros(8192, np.uint8), np.zeros(8192, np.uint8)]
    line, shown, marks, at, front = Line(period, sound), [], [], 0, None
    share = (period - T_SOUND - T_RUN) / period if sound else 1.0
    while at < fields:
        n = len(shown)
        hidden, base = pages[n % 2 ^ 1], 0x40 if n % 2 == 0 else 0x20        # the first one goes into page 2
        k = pace
        while True:
            new = frame(min(at + k, fields))
            if front is not None and at + k < fields and k < STILL and np.array_equal(new, front):
                k += 1                                      # nothing new yet
                continue
            todo, end, st = changes(hidden, new), (at + k) * FIELD + SHUT, line.state()
            if line.t + least(todo) / share * 0.9 > end:          # (not worth trying)
                k += 1
                continue
            if line.draw(todo, new, base, end):
                line.idle((at + k) * FIELD + OPEN)
                line.room(T_SHOW)
                if line.t <= end:
                    break
            line.back(st)
            k += 1
        line.out += bytes((SHOW, 1 - n % 2))
        marks.append(len(line.out))
        line.out += bytes((0, (line.t + 50) % FIELD // 21))
        at += k
        shown.append((at, line.t, new))
        line.t += T_SHOW + (5 if (n + 1) % 256 == 0 else 0)
        hidden[:] = new
        front = new
    for a, b in zip(marks, marks[1:]):                      # what the next picture needs, up to its own SHOW's end
        assert b - a < 250 * 256, "too much for one picture"
        line.out[a] = -(-(b - a) // 256)
    line.out += TAIL
    return line, shown


def fill_in(line, want):
    """Put the sound into a plan. want(t): what to put out at t seconds, 0 to 1"""
    import audioconv
    import dpavlib
    t = np.array([x[0] for x in line.samples]) / CPU_HZ
    levels = dpavlib.two_levels(want(t), audioconv.AY_LEVELS, GAP / line.period)
    for (_, at), a, b in zip(line.samples, levels[::2].tolist(), levels[1::2].tolist()):
        line.out[at], line.out[at + 1] = a, b


def smooth(x, rate, period=PERIOD):
    """A sound (-1 to 1, at 'rate') as fill_in wants it: limited to what the samples can carry"""
    import audioconv
    x = audioconv.compress(audioconv.lowpass(x, rate, 0.45 * CPU_HZ / period), rate)
    peak = np.abs(x).max() if len(x) else 0
    w = np.clip(0.5 + 0.48 * (x / peak * 0.95 if peak else x), 0, 1)
    n = min(int(0.03 * rate), len(w) // 2)
    ramp = np.linspace(0, 1, n)
    w[:n] *= ramp
    w[len(w) - n:] *= ramp[::-1]
    return lambda t: np.interp(t * rate, np.arange(len(w)), w, right=0.0)
