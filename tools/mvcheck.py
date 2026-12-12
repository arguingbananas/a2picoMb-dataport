"""mvcheck.py WAV [SKIP]: check a music-video soundtrack against mvtrack's score: find the first note
(after SKIP seconds), then the melody's pitch at each note's frame-locked time (6 fields a frame on a II+).
DC is removed per 5 ms block (MAME's AY output sits at a DC level when silent)."""
import sys, wave, numpy as np, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); import mvtrack
w = wave.open(sys.argv[1]); sr = w.getframerate(); skip = float(sys.argv[2]) if len(sys.argv) > 2 else 0.5
x = np.frombuffer(w.readframes(w.getnframes()), np.int16).reshape(-1, w.getnchannels()).astype(float)
blk = sr // 200; nb = len(x) // blk; xb = x[:nb * blk].reshape(nb, blk, -1)
ac = np.sqrt(((xb - xb.mean(1, keepdims=True)) ** 2).mean(1)); s0 = int(skip * 200)
start = (s0 + np.where(ac[s0:, -1] > 300)[0][0]) * blk
end = (s0 + np.where(ac[s0:].max(1) > 300)[0][-1]) * blk
FR = 6 * 17030 / 1.0205e6
def freq(n): return 440.0 * 2 ** ((12 * (int(n[1:]) + 1) + mvtrack.NOTE[n[0]] - 69) / 12)
ok = tot = 0; miss = []
for sec in range(2):
    for b in range(8):
        for e in range(8):
            m = mvtrack.MELODY[b][e]
            if not m: continue
            k = 32 + sec * 128 + b * 16 + e * 2
            a = start + int((k * FR + 0.015) * sr); z = a + int(0.15 * sr)
            seg = (x[a:z, 0] - x[a:z, 0].mean()) * np.hanning(z - a)
            sp = np.abs(np.fft.rfft(seg, 8 * len(seg))); f = np.fft.rfftfreq(8 * len(seg), 1 / sr)
            band = (f > 480) & (f < 1300); fp = f[band][sp[band].argmax()]
            tot += 1
            if abs(1200 * np.log2(fp / freq(m))) < 40: ok += 1
            else: miss.append((k, m, round(fp, 1)))
print("music %.2f-%.2f s (%.2f s); melody notes right at frame-locked times: %d of %d%s" % (
    start / sr, end / sr, (end - start) / sr, ok, tot, ("; misses %s" % miss[:6]) if miss else ""))
sys.exit(0 if ok == tot else 1)
