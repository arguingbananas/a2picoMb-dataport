"""USB-DEV: sample playback through the AY volume registers (the way Mockingboard speech and drum
players work) comes out right only if the card plays each register write at the time the 6502
made it.

The Apple II runs aysample.bin (make -C tests/hardware SLOT=n): channel A's volume on both chips
rewritten every 128 cycles from an 8-step sine, a 996.5 Hz tone for 4.1 s. This records the card's
USB audio meanwhile and checks each channel: the strongest frequency must be the tone, and most of
the sound (80 Hz-4 kHz) must be in it. Firmware that applies writes once per audio block (~1.45 ms,
before 2026-12-13) gives an alias near 300 Hz instead.

  pip install -r tests/hardware/requirements.txt
  python3 PATH/tests/hardware/ay_samples.py --port /dev/ttyS0      (from an a2kit checkout)

As with usb_reopen.py, nothing else may hold the card's capture device while it runs (on Linux,
unload a PipeWire loopback first).
"""
import argparse, os, sys, threading, time

import numpy as np
import sounddevice as sd

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from usb_reopen import RATE, find_device   # noqa: E402

CODE = 0x6000
TONE = 1020484 / 128 / 8      # the Apple II's clock / cycles per sample / samples per period
SKIP, SECONDS = 0.6, 3.0      # recorded from 0.6 s after the start, for 3 s (the tone lasts 4.1 s)
MIN_SHARE = 0.80              # of the 80 Hz-4 kHz power within 30 Hz of the tone (measured: see tests/README.md)
TOLERANCE = 5.0               # Hz


def analyse(ch):
    x = ch.astype(float) * np.hanning(len(ch))
    sp = np.abs(np.fft.rfft(x, 4 * len(x))) ** 2
    f = np.fft.rfftfreq(4 * len(x), 1 / RATE)
    band = (f > 80) & (f < 4000)
    peak = f[band][sp[band].argmax()]
    share = sp[band & (np.abs(f - TONE) < 30)].sum() / (sp[band].sum() or 1)
    rms = float(np.sqrt((ch.astype(float) ** 2).mean()))
    return peak, share, rms


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", required=True, help="a2kit receiver's serial port")
    ap.add_argument("--device", default="A2PicoMb", help="part of the card's capture device name")
    a = ap.parse_args()

    dev, name = find_device(a.device)
    sys.path.insert(0, os.path.join(os.getcwd(), "tools"))
    import send
    port = send.open_port(a.port, 115200)
    s = send.Sender(port, retries=5)
    s.send_blob(open(os.path.join(HERE, "aysample.bin"), "rb").read(), CODE)

    want = int(SECONDS * RATE)
    chunks, done, lock = [], threading.Event(), threading.Lock()
    rec = {"total": 0, "start": None}       # frames recorded; frame count when the program started

    def cb(data, frames, _time, _status):
        with lock:
            chunks.append(data.copy())
            rec["total"] += frames
            if rec["start"] is not None and rec["total"] - rec["start"] >= int((SKIP + SECONDS) * RATE):
                done.set()
    with sd.InputStream(device=dev, channels=2, samplerate=RATE, dtype="int16", callback=cb):
        time.sleep(0.3)                     # the stream is up before the tone starts
        with lock:
            rec["start"] = rec["total"]
        if not s.finish(CODE):
            print("note: no acknowledgement of the start (aysample has most likely started anyway)")
        done.wait(SKIP + SECONDS + 3)
    with lock:
        allx = np.concatenate(chunks) if chunks else np.zeros((0, 2))
    x = allx[rec["start"] + int(SKIP * RATE):][:want]
    time.sleep(1.0)                         # the program ends; the receiver listens again
    if len(x) < want:
        print("FAIL the stream delivered %d of %d frames" % (len(x), want)); sys.exit(1)

    bad = []
    for c, side in enumerate(("left", "right")):
        peak, share, rms = analyse(x[:, c])
        ok = abs(peak - TONE) <= TOLERANCE and share >= MIN_SHARE and rms > 200
        print("%-5s strongest %7.1f Hz (tone %.1f Hz), %4.1f%% of the sound in the tone, rms %.0f  %s" % (
            side, peak, TONE, 100 * share, rms, "ok" if ok else "BAD"))
        if not ok:
            bad.append(side)
    print("FAIL %s: writes are not played at their time" % " and ".join(bad) if bad else "PASS")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
