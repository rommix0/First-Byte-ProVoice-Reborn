"""Measure prosody of rendered speech: duration, speaking time, F0 level/range,
and the F0 contour over the utterance (autocorrelation pitch tracker)."""
import math, os, statistics as st, struct, sys, wave

here = os.path.dirname(os.path.abspath(__file__))


def load(path):
    w = wave.open(path)
    n, r, sw = w.getnframes(), w.getframerate(), w.getsampwidth()
    d = w.readframes(n)
    s = [(x - 128) / 128 for x in d] if sw == 1 else [v / 32768 for v in struct.unpack(f'<{n}h', d)]
    return s, r


def f0_track(s, r, win=0.04, hop=0.01, fmin=45, fmax=250):
    """Returns [(time, f0 or None, rms)] per frame (normalized autocorrelation)."""
    import numpy as np
    x = np.asarray(s, dtype=float)
    N, H = int(win * r), int(hop * r)
    lo, hi = int(r / fmax), int(r / fmin)
    out = []
    for i in range(0, len(x) - N - hi, H):
        a = x[i:i + N]
        e = math.sqrt(float(a @ a) / N)
        f = None
        if e > 0.02:
            seg = x[i:i + N + hi]
            c = np.array([a @ seg[L:L + N] for L in range(lo, hi)])
            eL = np.array([seg[L:L + N] @ seg[L:L + N] for L in range(lo, hi)])
            c = c / np.sqrt((a @ a) * eL + 1e-12)
            k = int(np.argmax(c))
            if c[k] > 0.6:
                f = r / (lo + k)
        out.append((i / r, f, e))
    return out


def summary(path):
    s, r = load(path)
    tr = f0_track(s, r)
    v = [f for t, f, e in tr if f]
    dur = len(s) / r
    peak = max((e for t, f, e in tr), default=0)
    active = sum(1 for t, f, e in tr if e > 0.1 * peak) * 0.01   # loudness-independent
    q = len(v) // 5 or 1
    return dict(dur=dur, active=active, f0med=st.median(v) if v else 0,
                f0lo=sorted(v)[len(v) // 10] if v else 0, f0hi=sorted(v)[9 * len(v) // 10] if v else 0,
                start=st.median(v[:q]) if v else 0, end=st.median(v[-q:]) if v else 0), tr


if __name__ == '__main__':
    ref = os.path.join(here, 'out', 'ref')
    n = len([f for f in os.listdir(ref) if f.startswith('emu') and f.endswith('.wav')])
    rows = []
    for i in range(n):
        for tag in sys.argv[1:] or ['emu', 'pv']:
            p = os.path.join(ref, f'{tag}{i}.wav')
            if os.path.exists(p):
                m, _ = summary(p)
                rows.append((tag, i, m))
                print(f"{tag}{i}: dur {m['dur']:5.2f}s active {m['active']:5.2f}s  F0 med {m['f0med']:5.1f} "
                      f"[{m['f0lo']:5.1f}..{m['f0hi']:5.1f}]  start {m['start']:5.1f} -> end {m['end']:5.1f}")
    for tag in sys.argv[1:] or ['emu', 'pv']:
        R = [m for t, i, m in rows if t == tag]
        if R:
            print(f"== {tag}: mean dur {st.mean(m['dur'] for m in R):.2f}s, active {st.mean(m['active'] for m in R):.2f}s, "
                  f"F0 med {st.mean(m['f0med'] for m in R):.1f}, range {st.mean(m['f0hi'] / m['f0lo'] for m in R if m['f0lo']):.2f}x, "
                  f"start/end {st.mean(m['start'] / m['end'] for m in R if m['end']):.2f}x")
