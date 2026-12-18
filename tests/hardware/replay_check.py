"""USB-DEV: does the card play a replay-test recording the way the replay test's known good output says?

The replay test (tests/host/test_replay.c) plays recorded Mockingboard music through the firmware's
own code on the host and compares the audio with known good files. This checks those files against
the card: the Apple II plays the same recording (replay.bin, from a table this script makes at
$7000), the card's USB audio is recorded, and it is compared with the host's output for the "usb"
schedule (tests/host/test_replay --wav). Pass: on each channel the level (RMS every 50 ms) differs
from the host's by at most --max-level on average, and the spectrogram (third-octave bands, 80 Hz-8 kHz)
correlates with the host's at least --min-spec. Neither can be exact: the AY's tone and noise
generators run at a phase of their own on each, so two tones on one chip beat a little differently.

  make -C tests/host && make -C tests/hardware SLOT=n
  pip install -r tests/hardware/requirements.txt
  python3 PATH/tests/hardware/replay_check.py --port /dev/ttyS0 tune groove     (from an a2kit checkout)

samples.mbw is too big for the Apple II's memory in this form; ay_samples.py checks sample playback
on the card. As with usb_reopen.py, nothing else may hold the card's capture device while it runs (on
Linux, unload a PipeWire loopback first). --simulate checks the table's timing in py65 instead (no
hardware; needs py65).
"""
import argparse, os, subprocess, sys, tempfile, threading, time, wave

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
CODE, TABLE, TABLE_END = 0x6000, 0x7000, 0x9600
REPLAY_CLOCK = 1022727        # the clock test_replay.c turns cycles into time with
APPLE_CLOCK = 1020484         # a II+'s average PHI0 (65 cycles a line, one of them long)
# replay.s's cycles from one write's first store to the next's, apart from the wait
AFTER = {"write": 48, "reset": 15}
ADV, ADV_PAGE, BEFORE = 13, 20, 18 + 26


def read_mbw(path):
    b = open(path, "rb").read()
    if b[:4] != b"MBW1":
        sys.exit("%s: not an MBW1 file" % path)
    i, t, ev = 4, 0, []
    while i < len(b):
        d = shift = 0
        while True:
            x = b[i]; i += 1
            d |= (x & 0x7F) << shift; shift += 7
            if not x & 0x80:
                break
        t += d
        cr = b[i]; i += 1
        if cr & 0x80:
            ev.append((t, cr, 0))
        else:
            ev.append((t, cr, b[i])); i += 1
    return ev


def wait_choice(g):
    """The (L, H) whose wait 5L + 1284H + 3 is nearest g cycles (at least 8)."""
    best = None
    for h in range(max(0, (g - 8) // 1284 - 1), max(0, (g - 8) // 1284) + 2):
        L = min(256, max(1, round((g - 3 - 1284 * h) / 5)))
        w = 5 * L + 1284 * h + 3
        if best is None or abs(w - g) < abs(best[2] - g):
            best = (L, h, w)
    return best


MAX_WAIT = 5 * 256 + 1284 * 254 + 3     # the longest wait one entry holds (H+1 = 255), 0.32 s
FILLER = 0x0E                           # a write to register 14 (an I/O port, no sound) to wait longer


def make_table(ev, scale=1.0):
    """Table bytes, and the cycle each recorded write's first store will come at (first = 0). `scale`
    turns the recording's cycles into the Apple II's (see APPLE_CLOCK)."""
    tab, times, recorded = bytearray(), [], []
    actual = None
    t0 = ev[0][0]
    prev_after = 0

    def entry(want):
        nonlocal actual, prev_after
        if actual is None:
            L, h, w = 1, 0, 8
            actual = 0
        else:
            addr_lo = (TABLE + len(tab) - 4) & 0xFF
            fixed = prev_after + (ADV_PAGE if addr_lo == 0xFC else ADV) + BEFORE
            L, h, w = wait_choice(min(MAX_WAIT, max(8, want - actual - fixed)))
            actual += fixed + w
        return L, h
    for t, cr, v in ev:
        want = round((t - t0) * scale)
        while actual is not None and want - actual > MAX_WAIT + 200:
            L, h = entry(actual + MAX_WAIT)
            tab += bytes((L & 0xFF, h + 1, FILLER, 0))
            recorded.append(False)
            prev_after = AFTER["write"]
        L, h = entry(want)
        times.append(actual)
        tab += bytes((L & 0xFF, h + 1, cr, v))
        recorded.append(True)
        prev_after = AFTER["reset" if cr & 0x80 else "write"]
    tab += bytes((1, 1, 0xFF, 0))
    if TABLE + len(tab) > TABLE_END:
        sys.exit("the table (%d bytes) doesn't fit $%04X-$%04X" % (len(tab), TABLE, TABLE_END))
    return bytes(tab), times, recorded


def simulate(code, tab, times, recorded):
    """Run replay.bin in py65 and check each write's first store lands at the predicted cycle."""
    from py65.devices.mpu6502 import MPU
    mpu = MPU()
    mpu.memory[CODE:CODE + len(code)] = list(code)
    mpu.memory[TABLE:TABLE + len(tab)] = list(tab)
    mpu.memory[0x01FD], mpu.memory[0x01FC] = 0x00, 0x00   # RTS to $0001: the end
    mpu.sp, mpu.pc = 0xFB, CODE
    slot_hi = code[6]                                     # php, sei, lda #$FF, sta VIA0+V_DDRA: $Cn
    starts = []                                           # (cycle, register offset, value) per store
    while mpu.pc != 0x0001:
        before, pc = mpu.processorCycles, mpu.pc
        mpu.step()
        if mpu.memory[pc] == 0x9D and mpu.memory[pc + 2] == slot_hi:      # STA abs,X into the card
            starts.append((before, (mpu.memory[pc + 1] + mpu.x) & 0x7F, mpu.a))
    # each write's time: its register-number store (ORA, the first of two); a reset's: ORB = 0
    firsts, k = [], 0
    for i in range(len(tab) // 4 - 1):
        cr = tab[4 * i + 2]
        reset = cr & 0x80
        while not (starts[k][1] == (0 if reset else 1) and (not reset or starts[k][2] == 0)):
            k += 1
        if recorded[i]:
            firsts.append(starts[k][0])
        k += 1 if reset else 4                            # past this write's value store
    err = [f - firsts[0] - t for f, t in zip(firsts, times)]
    print("  simulated %d writes: the timing model is off by %d to %d cycles" % (len(firsts), min(err), max(err)))
    return max(abs(e) for e in err) == 0


def host_wav(name):
    exe = os.path.join(ROOT, "tests", "host", "test_replay")
    if not os.path.exists(exe):
        sys.exit("build the replay test first: make -C tests/host")
    d = tempfile.mkdtemp(prefix="replay-")
    subprocess.run([exe, "--wav", d, os.path.join(ROOT, "tests", "replay")], check=True,
                   stdout=subprocess.DEVNULL)
    with wave.open(os.path.join(d, name + "-usb.wav")) as w:
        x = np.frombuffer(w.readframes(w.getnframes()), dtype="<i2").reshape(-1, 2).astype(float)
    return x, 44100


def envelope(x, rate, hop=0.001):
    n = int(rate * hop)
    m = len(x) // n
    return np.sqrt((x[:m * n].reshape(m, n) ** 2).mean(axis=1))


def bands(x, rate, hop=480, n=2048):
    """Energy in third-octave bands from 80 Hz to 8 kHz, in dB, every `hop` samples; 80 dB of range."""
    win = np.hanning(n)
    f = np.fft.rfftfreq(n, 1 / rate)
    edges = 80 * 2 ** (np.arange(0, 21) / 3)
    p = np.array([np.abs(np.fft.rfft(x[i:i + n] * win)) ** 2 for i in range(0, len(x) - n, hop)])
    e = np.stack([p[:, (f >= lo) & (f < hi)].sum(axis=1) for lo, hi in zip(edges, edges[1:])], axis=1)
    db = 10 * np.log10(e + 1e-9)
    return np.maximum(db, db.max() - 80)


def compare(host, card, rate):
    """host and card: (n, 2) at `rate`, the card's longer. Per channel: the mean difference of the level
    (50 ms steps) relative to the host's, the correlation of the third-octave spectrogram, and the
    card's overall level over the host's."""
    eh = envelope(host.sum(axis=1), rate)
    ec = envelope(card.sum(axis=1), rate)
    scores = np.correlate(ec - ec.mean(), eh - eh.mean(), mode="valid")
    start = int(scores.argmax()) * int(rate * 0.001)
    card = card[start:start + len(host)]
    out = []
    for ch in range(2):
        a, b = envelope(host[:, ch], rate, 0.05), envelope(card[:, ch], rate, 0.05)
        m = min(len(a), len(b))
        a, b = a[:m], b[:m]
        sound = np.maximum(a, b) > 200
        diff = np.abs(a - b)[sound].mean() / a[sound].mean() if sound.any() else 1.0
        sa, sb = bands(host[:, ch], rate), bands(card[:, ch], rate)
        m = min(len(sa), len(sb))
        spec_r = np.corrcoef(sa[:m].ravel(), sb[:m].ravel())[0, 1]
        level = (b.mean() / a.mean()) if a.mean() else 0.0
        out.append((diff, spec_r, level))
    return out, start / rate


def record_and_play(sender, dev, seconds, rate):
    import sounddevice as sd
    chunks, lock = [], threading.Lock()

    def cb(data, frames, _time, _status):
        with lock:
            chunks.append(data.copy())
    with sd.InputStream(device=dev, channels=2, samplerate=rate, dtype="int16", callback=cb):
        time.sleep(0.5)
        if not sender.finish(CODE):
            print("note: no acknowledgement of the start (the player has most likely started anyway)")
        time.sleep(seconds + 1.5)
    with lock:
        return np.concatenate(chunks).astype(float)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("recordings", nargs="*", default=["tune", "groove"])
    ap.add_argument("--port", help="a2kit receiver's serial port")
    ap.add_argument("--device", default="A2PicoMb", help="part of the card's capture device name")
    ap.add_argument("--simulate", action="store_true", help="check the table's timing in py65 only")
    ap.add_argument("--max-level", type=float, default=0.065, help="mean level difference (see tests/README.md)")
    ap.add_argument("--min-spec", type=float, default=0.95, help="spectrogram correlation")
    ap.add_argument("--save", help="directory to keep the card's recordings in (WAV)")
    a = ap.parse_args()
    code = open(os.path.join(HERE, "replay.bin"), "rb").read()
    ok = True
    for name in a.recordings:
        ev = read_mbw(os.path.join(ROOT, "tests", "replay", name + ".mbw"))
        # the player keeps the recording's time on the Apple II's clock, which runs a little slower than
        # the one the replay test turns cycles into time with; the AY's pitch doesn't depend on it
        scale = 1.0 if a.simulate else APPLE_CLOCK / REPLAY_CLOCK
        tab, times, recorded = make_table(ev, scale)
        late = max(t - round((e[0] - ev[0][0]) * scale) for t, e in zip(times, ev))
        print("%s: %d writes, a %d-byte table; at most %.1f ms behind the recording" % (
            name, len(ev), len(tab), late / 1000))
        if a.simulate:
            ok &= simulate(code, tab, times, recorded)
            continue
        if not a.port:
            sys.exit("--port needed (or --simulate)")
        from usb_reopen import RATE, find_device
        dev, _ = find_device(a.device)
        sys.path.insert(0, os.path.join(os.getcwd(), "tools"))
        import send
        s = send.Sender(send.open_port(a.port, 115200), retries=5)
        s.send_blob(tab, TABLE)
        s.send_blob(code, CODE)
        host, hrate = host_wav(name)
        # the host's output at the card's USB rate, by linear interpolation as the card does it
        n = int(len(host) * RATE / hrate)
        src = np.arange(n) * hrate / RATE
        host48 = np.stack([np.interp(src, np.arange(len(host)), host[:, c]) for c in range(2)], axis=1)
        card = record_and_play(s, dev, len(host) / hrate, RATE)
        time.sleep(1.0)
        if a.save:
            os.makedirs(a.save, exist_ok=True)
            with wave.open(os.path.join(a.save, name + "-card.wav"), "wb") as w:
                w.setnchannels(2); w.setsampwidth(2); w.setframerate(RATE)
                w.writeframes(card.astype("<i2").tobytes())
        if len(card) < len(host48):
            print("FAIL %s: the stream delivered %d of %d frames" % (name, len(card), len(host48)))
            ok = False
            continue
        res, at = compare(host48, card, RATE)
        for ch, (diff, spec_r, level) in zip(("left", "right"), res):
            good = diff <= a.max_level and spec_r >= a.min_spec
            ok &= good
            print("  %s %s: level differs %.1f%%, spectrogram r=%.3f, level card/host %.2f (from %.2f s)%s" % (
                name, ch, 100 * diff, spec_r, level, at, "" if good else "  FAIL"))
    print("PASS" if ok else "FAIL")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
