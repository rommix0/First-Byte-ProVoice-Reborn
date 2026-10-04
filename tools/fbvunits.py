"""Demi-diphone units for the voice builder (fbvbuild.py): where to cut the
corpus, which token to use for every phoneme pair, and what fills the gaps.

A ProVoice font plays phonemes prev -> cur as L[prev][cur] (the second half
of prev, heading into cur) then R[prev][cur] (the first half of cur, coming
out of prev).  One corpus token of a followed by b supplies both: L =
mid(a) -> boundary, R = boundary -> mid(b), so every a|b transition is real
recorded speech and units join only at phone midpoints.  Voiced halves are
stored one pitch period per record (the engine retunes each period to the
target pitch and repeats it to the target length); unvoiced halves as
CHUNK-second pieces.
"""
from collections import Counter, defaultdict
from dataclasses import dataclass, field, replace
import functools

import numpy as np
from scipy.fft import dct

from fbvalign import VOWELS, as_float

VOICED = VOWELS | set('L l m n N y r w b d g v D z Z'.split())
CHUNK = 0.009            # unvoiced record, seconds (ESNA2K6: ~200 samples at 22050 Hz)
MIN_F0, MAX_F0 = 50, 400
PEAK_AT = 0.10           # a voiced record's largest sample, as a fraction of it (ESNA2K6 median)
MARK_AT = 0.71           # its pitch mark (ESNA2K6: len2 = 0.29 len, counted from the end)
CLASS_MAX = 4.0          # phone_distance up to which a stand-in counts as the same class


@dataclass
class Utt:
    uid: str
    x: np.ndarray        # int16 samples at the source rate
    sr: int
    segs: list           # [Seg] from fbvalign.align
    starts: np.ndarray   # period starts in samples (repaired pitch marks + phase shift)
    feat: dict = field(default_factory=dict)   # seg index -> (mfcc, rms) at its midpoint


@dataclass
class Unit:
    uid: str             # utterance it is cut from ('' = silence)
    recs: list           # [(s0, s1, voiced)] contiguous source-sample ranges
    gain: tuple          # (s0, g0, s1, g1): linear gain ramp over source samples
    score: float
    pair: tuple          # (a, b) of the token it comes from
    source: str = 'direct'   # direct / donor / class / fallback / silence


SILENCE = Unit('', [], (0, 1.0, 1, 1.0), 0.0, ('$', '$'), 'silence')

# (height 0 high .. 3 low, backness 0 front .. 2 back, rounded or r-coloured/diphthong)
VOWEL_F = {'i': (0, 0, 0), '+': (0, 0, 0), 'I': (1, 0, 0), '!': (1, 1, 0), 'e': (1, 0, 1),
           'E': (2, 0, 0), '@': (3, 0, 0), '^': (2, 1, 0), '%': (2, 1, 0), '&': (2, 1, 1),
           'R': (2, 1, 1), 'a': (3, 2, 0), 'c': (2, 2, 1), 'o': (1, 2, 1), 'U': (1, 2, 1),
           'u': (0, 2, 1), 'Y': (3, 1, 1), 'O': (2, 2, 1), 'A': (3, 1, 1)}
# (place 0 labial .. 7 glottal, manner, voiced)
CONS_F = {'P': (0, 'stop', 0), 'p': (0, 'stop', 0), 'b': (0, 'stop', 1), 'm': (0, 'nasal', 1),
          'w': (0, 'glide', 1), 'f': (1, 'fric', 0), 'v': (1, 'fric', 1), 'H': (2, 'fric', 0),
          'D': (2, 'fric', 1), 'T': (3, 'stop', 0), 't': (3, 'stop', 0), 'X': (3, 'stop', 1),
          'd': (3, 'stop', 1), 'n': (3, 'nasal', 1), 's': (3, 'fric', 0), 'z': (3, 'fric', 1),
          'l': (3, 'liquid', 1), 'L': (3, 'liquid', 1), 'r': (4, 'liquid', 1), 'S': (4, 'fric', 0),
          'Z': (4, 'fric', 1), 'y': (5, 'glide', 1), 'K': (6, 'stop', 0), 'k': (6, 'stop', 0),
          'g': (6, 'stop', 1), 'N': (6, 'nasal', 1), 'h': (7, 'fric', 0)}
# allophones of one phoneme: interchangeable at half a step
NEAR = [set('Pp'), set('Tt'), set('Kk'), set('lL'), set('R&'), set('i+'), set('I!%')]


def phone_distance(a, b):
    """How far phoneme b is from a as a stand-in (0 same, <= CLASS_MAX same class)."""
    if a == b:
        return 0.0
    if any(a in s and b in s for s in NEAR):
        return 0.5
    if a == '$' or b == '$':
        return 20.0
    if a in VOWEL_F and b in VOWEL_F:
        x, y = VOWEL_F[a], VOWEL_F[b]
        return 1.0 + abs(x[0] - y[0]) + abs(x[1] - y[1]) + abs(x[2] - y[2])
    if a in CONS_F and b in CONS_F:
        x, y = CONS_F[a], CONS_F[b]
        return 1.0 + abs(x[0] - y[0]) / 2 + 2 * (x[1] != y[1]) + (x[2] != y[2])
    return 10.0


def snap(starts, t, lo, hi):
    """The period start nearest sample t within [lo, hi]; t itself if none."""
    c = starts[(starts >= lo) & (starts <= hi)]
    return int(c[np.argmin(np.abs(c - t))]) if len(c) else int(t)


def cut_points(u, k):
    """Source-sample cuts (c0, cb, c1) of the token segs[k] -> segs[k+1]: the
    two phone midpoints and the boundary, snapped to period starts in voiced
    phones (the boundary only when both sides are voiced).  A '$' side
    collapses onto the boundary."""
    a, b, sr, st = u.segs[k], u.segs[k + 1], u.sr, u.starts
    A0, B, B1 = int(round(a.t0 * sr)), int(round(a.t1 * sr)), int(round(b.t1 * sr))
    ma, mb = int(round((a.t0 + a.t1) / 2 * sr)), int(round((b.t0 + b.t1) / 2 * sr))
    va, vb = a.sym in VOICED, b.sym in VOICED
    cb = snap(st, B, ma, mb) if va and vb else B
    if a.sym == '$':
        c0 = cb
    else:
        c0 = snap(st, ma, A0, cb - 1) if va else ma
    if b.sym == '$':
        c1 = cb
    else:
        c1 = snap(st, mb, cb + 1, B1) if vb else mb
    return c0, cb, c1


def _chunks(p, q, n):
    """[p, q) in pieces of n samples; the last piece takes any rest under n/3."""
    out = []
    while q > p:
        step = q - p if q - p < n + n // 3 else n
        out.append((p, p + step, False))
        p += step
    return out


def span_records(starts, s, e, voiced, sr):
    """Split [s, e) into contiguous records (s0, s1, voiced).  In a voiced
    phone each piece between two period starts that is one plausible period
    long is a voiced record; everything else becomes unvoiced chunks."""
    if e <= s:
        return []
    pts, sset = [s, e], set()
    if voiced:
        pts = [s] + [int(v) for v in starts[(starts > s) & (starts < e)]] + [e]
        sset = {int(v) for v in starts[(starts >= s) & (starts <= e)]}
    lo, hi = sr / MAX_F0, sr / MIN_F0
    out = []
    for p, q in zip(pts, pts[1:]):
        if p in sset and q in sset and lo <= q - p <= hi:
            out.append((p, q, True))
        else:
            out += _chunks(p, q, int(round(CHUNK * sr)))
    return out


def phase_shift(utts):
    """Samples to add to every period start so that a period's largest sample
    sits PEAK_AT into it, as in First Byte's voices.  Measured over the
    corpus's vowel periods with a circular mean, so the ZFF mark polarity
    does not matter."""
    angles, periods = [], []
    for u in utts:
        for s in u.segs:
            if s.sym not in VOWELS or not s.usable:
                continue
            m = u.starts[(u.starts >= s.t0 * u.sr) & (u.starts < s.t1 * u.sr)]
            for a, b in zip(m, m[1:]):
                p = int(b - a)
                if u.sr / MAX_F0 <= p <= u.sr / MIN_F0:
                    k = int(np.argmax(np.abs(as_float(u.x[a:b]))))
                    angles.append(2 * np.pi * k / p)
                    periods.append(p)
    if not angles:
        return 0
    phi = (np.angle(np.mean(np.exp(1j * np.array(angles)))) / (2 * np.pi)) % 1.0
    lead = ((phi - PEAK_AT + 0.5) % 1.0) - 0.5
    return int(round(lead * float(np.median(periods))))
