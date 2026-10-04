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


# ---------------------------------------------------------------- features

@functools.lru_cache(maxsize=8)
def _melbank(sr, nbins, nfilt=26):
    mel = lambda f: 2595 * np.log10(1 + f / 700)
    imel = lambda m: 700 * (10 ** (m / 2595) - 1)
    edges = imel(np.linspace(0, mel(sr / 2), nfilt + 2))
    f = np.linspace(0, sr / 2, nbins)
    fb = np.zeros((nfilt, nbins))
    for i in range(nfilt):
        lo, c, hi = edges[i:i + 3]
        fb[i] = np.clip(np.minimum((f - lo) / (c - lo), (hi - f) / (hi - c)), 0, None)
    return fb


def mfcc(x, sr, t):
    """MFCCs c1..c12 of a 25 ms Hamming frame centred on sample t."""
    n = int(0.025 * sr)
    a = max(0, t - n // 2)
    fr = as_float(x[a:a + n])
    if len(fr) < n:
        fr = np.pad(fr, (0, n - len(fr)))
    spec = np.abs(np.fft.rfft(fr * np.hamming(n), 1 << (n - 1).bit_length())) ** 2
    return dct(np.log(_melbank(sr, len(spec)) @ spec + 1e-10), norm='ortho')[1:13]


def rms(x, sr, t):
    """RMS of the 20 ms around sample t."""
    h = int(0.01 * sr)
    seg = as_float(x[max(0, t - h):t + h])
    return float(np.sqrt(np.mean(seg ** 2))) if len(seg) else 0.0


def local_f0(starts, sr, t):
    """F0 from the four period starts around sample t, None if they are not
    plausible periods (unvoiced)."""
    i = int(np.searchsorted(starts, t))
    d = np.diff(starts[max(0, i - 2):i + 2])
    d = d[(d >= sr / MAX_F0) & (d <= sr / MIN_F0)]
    return sr / float(np.median(d)) if len(d) else None


def _periods(u, s0, s1):
    st = u.starts[(u.starts >= s0) & (u.starts <= s1)]
    d = np.diff(st)
    return d[(d >= u.sr / MAX_F0) & (d <= u.sr / MIN_F0)]


@dataclass
class Stats:
    half: dict           # phoneme -> median half duration, seconds
    level: dict          # phoneme -> median RMS at the midpoint
    mean: dict           # phoneme -> mean MFCC at the midpoint
    std: dict            # phoneme -> MFCC standard deviation
    f0: float            # speaker's median F0 over vowel periods, Hz


def phone_stats(utts):
    """Per-phoneme medians over the usable segments; fills u.feat."""
    half, level, mf, f0s = defaultdict(list), defaultdict(list), defaultdict(list), []
    for u in utts:
        for k, s in enumerate(u.segs):
            if not s.usable or s.sym in ('$', '?'):
                continue
            mid = int(round((s.t0 + s.t1) / 2 * u.sr))
            u.feat[k] = (mfcc(u.x, u.sr, mid), rms(u.x, u.sr, mid))
            half[s.sym].append((s.t1 - s.t0) / 2)
            level[s.sym].append(u.feat[k][1])
            mf[s.sym].append(u.feat[k][0])
            if s.sym in VOWELS:
                f0s += list(u.sr / _periods(u, s.t0 * u.sr, s.t1 * u.sr))
    return Stats({p: float(np.median(v)) for p, v in half.items()},
                 {p: float(np.median(v)) for p, v in level.items()},
                 {p: np.mean(v, axis=0) for p, v in mf.items()},
                 {p: np.std(v, axis=0) + 1e-6 for p, v in mf.items()},
                 float(np.median(f0s)) if f0s else 100.0)


# ---------------------------------------------------------------- selection

# score weights (lower score = better token)
W = dict(dur=1.0, f0=2.0, jit=5.0, spec=0.5, stress=-0.3, prepause=1.0)


def score(u, k, cuts, st):
    """How unsuitable token segs[k] -> segs[k+1] is: halves far from the
    phoneme's median length; boundary F0 far from the speaker's (the engine
    retunes it); irregular periods (creak); midpoint spectra far from the
    phoneme's centroid (joins happen there); stressed vowels are preferred,
    phones before a pause (often creaky) avoided."""
    c0, cb, c1 = cuts
    a, b = u.segs[k], u.segs[k + 1]
    total = 0.0
    for s, idx, half in ((a, k, (cb - c0) / u.sr), (b, k + 1, (c1 - cb) / u.sr)):
        if s.sym == '$':
            continue
        total += W['dur'] * abs(np.log(max(half, 1e-3) / st.half[s.sym]))
        total += W['spec'] * float(np.mean(np.abs((u.feat[idx][0] - st.mean[s.sym]) / st.std[s.sym])))
        if s.stressed:
            total += W['stress']
    if a.sym in VOICED or b.sym in VOICED:
        f = local_f0(u.starts, u.sr, cb)
        if f:
            total += W['f0'] * abs(np.log(f / st.f0))
    d = np.concatenate([_periods(u, c0, cb) if a.sym in VOICED else [],
                        _periods(u, cb, c1) if b.sym in VOICED else []])
    if len(d) >= 3:
        total += W['jit'] * float(np.mean(np.abs(np.diff(d)) / d[1:]))
    if b.sym != '$' and k + 2 < len(u.segs) and u.segs[k + 2].sym == '$':
        total += W['prepause']
    return total


def _gains(u, k, cuts, st):
    """Gain ramp that brings both midpoints to the phoneme's median level."""
    c0, cb, c1 = cuts

    def g(idx):
        s = u.segs[idx]
        if s.sym == '$':
            return None
        r = u.feat[idx][1]
        return float(np.clip(st.level[s.sym] / r, 0.25, 4.0)) if r > 0 else 1.0
    ga, gb = g(k), g(k + 1)
    ga = gb if ga is None else ga
    gb = ga if gb is None else gb
    return (c0, ga, c1, gb)


def select(utts, st):
    """The best-scoring token of every pair that occurs -> (L, R) tables."""
    best = {}
    for u in utts:
        for k in range(len(u.segs) - 1):
            a, b = u.segs[k], u.segs[k + 1]
            if '?' in (a.sym, b.sym) or not (a.usable and b.usable) or a.sym == b.sym == '$':
                continue
            cuts = c0, cb, c1 = cut_points(u, k)
            if a.sym != '$' and cb - c0 < 0.005 * u.sr:
                continue
            if b.sym != '$' and c1 - cb < 0.005 * u.sr:
                continue
            sc = score(u, k, cuts, st)
            if (a.sym, b.sym) not in best or sc < best[(a.sym, b.sym)][0]:
                best[(a.sym, b.sym)] = (sc, u, k, cuts)
    L, R = {}, {}
    for (a, b), (sc, u, k, cuts) in best.items():
        c0, cb, c1 = cuts
        g = _gains(u, k, cuts, st)
        L[(a, b)] = SILENCE if a == '$' else \
            Unit(u.uid, span_records(u.starts, c0, cb, a in VOICED, u.sr), g, sc, (a, b))
        R[(a, b)] = SILENCE if b == '$' else \
            Unit(u.uid, span_records(u.starts, cb, c1, b in VOICED, u.sr), g, sc, (a, b))
    return L, R


def fill(table, side, symbols, donor):
    """Complete one table (side 0 = L, the half of a; 1 = R, the half of b).
    A missing slot takes, in order: a unit of a slot the donor font gives the
    same list, with the same own phoneme (First Byte's own judgement of
    interchangeable contexts); the unit with the nearest other-side phoneme,
    if within CLASS_MAX; the own phoneme's best-scoring unit from any context;
    for a phoneme with no units at all, the nearest phoneme's best unit if
    within CLASS_MAX, else silence."""
    direct = {k: u for k, u in table.items() if u is not SILENCE}
    out = dict(table)
    groups = defaultdict(list)
    for k, v in donor.items():
        if v != 0xFFFF:                  # the engine's "play nothing": not one shared list
            groups[v].append(k)
    best_own = {}
    for k, u in direct.items():
        if k[side] not in best_own or u.score < best_own[k[side]].score:
            best_own[k[side]] = u
    for a in symbols:
        for b in symbols:
            k = (a, b)
            if k in out:
                continue
            own, other = k[side], k[1 - side]
            if own == '$':
                out[k] = SILENCE
                continue
            same = [direct[s] for s in groups.get(donor.get(k), ()) if s in direct and s[side] == own]
            if same:
                out[k] = replace(min(same, key=lambda u: u.score), source='donor')
                continue
            near = [(phone_distance(other, s[1 - side]), u.score, s) for s, u in direct.items() if s[side] == own]
            if near:
                d, _, s = min(near)
                out[k] = replace(direct[s], source='class') if d <= CLASS_MAX \
                    else replace(best_own[own], source='fallback')
                continue
            sub = sorted((phone_distance(own, o), o) for o in best_own)
            out[k] = replace(best_own[sub[0][1]], source='fallback') \
                if sub and sub[0][0] <= CLASS_MAX else SILENCE
    return out, Counter(u.source for u in out.values())
