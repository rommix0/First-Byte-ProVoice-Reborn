"""Pitch-contour smoothness: spikes = voiced frames whose F0 departs >25% from
the median of their +-5-frame neighbourhood (ignoring ~2:1 tracker octave
errors); reported per 100 voiced frames, alongside median F0."""
import os, shutil, statistics as st, struct, sys
import numpy as np
from prosody import load, f0_track
from sbref import CORPUS

here = os.path.dirname(os.path.abspath(__file__))


def spikes(path):
    s, r = load(path)
    f = [x for t, x, e in f0_track(s, r)]
    v = [(i, x) for i, x in enumerate(f) if x]
    n = 0
    for k, (i, x) in enumerate(v):
        nb = [y for j, y in v[max(0, k - 5):k + 6] if j != i]
        if len(nb) < 4:
            continue
        m = st.median(nb)
        q = x / m
        if (q > 1.25 or q < 0.8) and not (1.8 < q < 2.2 or 0.45 < q < 0.56):
            n += 1
    return n, len(v), st.median([x for i, x in v]) if v else 0


def report(tag, folder='ref'):
    S = [spikes(os.path.join(here, 'out', folder, f'{tag}{i}.wav')) for i in range(len(CORPUS))]
    rate = 100 * sum(a for a, b, c in S) / max(1, sum(b for a, b, c in S))
    return rate, st.mean(c for a, b, c in S)


if __name__ == '__main__':
    for tag in sys.argv[1:] or ['emu', 'pv', 'fit']:
        rate, f0 = report(tag)
        print(f'{tag:5s} spikes {rate:5.1f} per 100 voiced frames   median F0 {f0:5.1f} Hz')
