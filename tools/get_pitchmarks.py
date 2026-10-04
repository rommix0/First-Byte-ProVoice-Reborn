# pitchmark distance (samples) to hertz:
#
#       f0 = sample_rate / pitchmark_distance
#
# pitch mark detector (zfr method)
#
# author: anthony c. bartman (@rommix0)
# date:   6/23/2026
#
# 2026-10-03, for tools/fbvbuild.py: moved to tools/ and made importable
# (arguments are parsed under __main__ only); zfr() filters its own argument
# (it read the global `data`, so it only worked as a script); differencing
# and trend removal are vectorized, and the trend removal keeps the length;
# defaults retuned on CMU ARCTIC BDL vowels (periods jumping > 20%: 5.7% with
# r=0.98 / 15 ms, 3.5% with r=0.995 / 1.5 median periods); repair() added.
#
# usage: get_pitchmarks.py {wav_file}   -> "seconds<TAB>f0" per mark

from scipy.signal import filtfilt
import soundfile as sf
import numpy as np
import sys


# zero frequency resonator filter
def zfr(aud, sr=16000, r=0.995, win=0.012):
    """Zero-frequency filtered `aud`: same length, peak 1.  win = trend
    removal window in seconds (about 1.5 pitch periods)."""
    w = max(3, int(sr * win) | 1)            # odd, so the moving average is centred
    window = np.ones(w)
    norm = np.convolve(np.ones(len(aud)), window, mode='same')

    def detrender(x):
        return x - np.convolve(x, window, mode='same') / norm

    # difference the signal
    new_data = np.diff(aud, prepend=aud[0])

    # IIR zero phase zero frequency resonator
    new_data = filtfilt([1.0], [1.0, -r], new_data)
    new_data = filtfilt([1.0], [1.0, -r], new_data)

    # detrend signal
    for i in range(4):
        new_data = detrender(new_data)

    # scale it down
    peak = np.amax(np.abs(new_data))
    return new_data / peak if peak > 0 else new_data


def _crossings(filtered):
    return np.nonzero((filtered[:-1] > 0) & (filtered[1:] < 0))[0]


# get pitchmarks (all-in-one function)
def get_pitchmarks(aud, sr=16000, r=0.995, win=None):
    """Negative-going zero crossings of the ZFF signal, after a leading 0.
    win=None: 1.5 median periods, measured by a first 12 ms pass."""
    if win is None:
        d = np.diff(_crossings(zfr(aud, sr, r, 0.012)))
        d = d[(d >= sr / 400) & (d <= sr / 50)]
        win = 1.5 * float(np.median(d)) / sr if len(d) else 0.012
    return np.append(0, _crossings(zfr(aud, sr, r, win))).astype(np.int64)


# determine good pitchmark distance range
# using the z-score method
def determine_good_range(pm, alpha=3.0):
    diffs = np.diff(pm)
    mn = np.mean(diffs)
    sd = np.std(diffs)
    min_pmd = np.floor(mn - alpha * sd)
    max_pmd = np.floor(mn + alpha * sd)
    return min_pmd, max_pmd


def select_marks(pm):
    """The CLI's filter: skip marks that would make a period shorter than
    the z-score range (keeping the earlier mark), and keep the last one."""
    pm_min, pm_max = determine_good_range(pm)
    best_pm = [pm[0]]; mod = None
    for x in range(1, len(pm)):
        if mod is not None:
            # fallback if pitchmark distance too short
            diff = pm[x] - mod
        else:
            diff = pm[x] - pm[x-1]
        if diff >= pm_min and diff <= pm_max:
            best_pm.append(pm[x])
            mod = None
        elif diff < pm_min and mod is None:
            mod = pm[x-1]
        elif diff > pm_max:
            # fallback distance overshot too: restart from the previous mark.
            # (The original kept `mod` forever, so after a short first period
            # such as 0 -> 65 -> 236 no later mark was ever accepted.)
            mod = None
    # add last pitchmark if not seen
    if best_pm[-1] != pm[-1]:
        best_pm.append(pm[-1])
    return best_pm, pm_min, pm_max


def repair(marks, spans, lo=0.6, hi=1.6):
    """Fix marks inside voiced spans [(start, end), ...] against the span's
    median period: a mark closer than lo x median to the previous kept mark
    is dropped; a gap over hi x median gets evenly spaced marks.  Marks
    outside every span are returned unchanged."""
    marks = np.asarray(marks, dtype=np.int64)
    inside = np.zeros(len(marks), bool)
    out = []
    for a, b in spans:
        sel = (marks >= a) & (marks < b)
        inside |= sel
        m = [int(v) for v in marks[sel]]
        if len(m) < 3:
            out += m
            continue
        med = float(np.median(np.diff(m)))
        kept = [m[0]]
        for v in m[1:]:
            if v - kept[-1] >= lo * med:
                kept.append(v)
        fixed = [kept[0]]
        for v in kept[1:]:
            p = v - fixed[-1]
            if p > hi * med:
                n = int(round(p / med))
                base = fixed[-1]
                fixed += [base + int(round(p * k / n)) for k in range(1, n)]
            fixed.append(v)
        out += fixed
    out += [int(v) for v in marks[~inside]]
    return np.array(sorted(set(out)), dtype=np.int64)


def main(args):
    if len(args) != 1:
        print('usage: get_pitchmarks.py {wav_file}')
        return 1
    in_file = args[0]

    # load in the audio file to evaluate
    data, sr = sf.read(in_file)

    # get pitchmarks
    pm = get_pitchmarks(data, sr)

    # find the best pitchmarks
    best_pm, pm_min, pm_max = select_marks(pm)

    # output best pitchmarks to standard output
    prev_mark = 0
    for mark in best_pm:
        dist = mark - prev_mark
        prev_mark = mark
        if dist >= pm_min and dist <= pm_max:
            # simple voicing detection
            # and conversion to F0 (hz)
            f0 = sr / dist
        else:
            f0 = 0.0

        # pitchmark in seconds
        pmark = mark / sr

        # print to standard output
        print(f'{pmark:.6f}\t{f0:.1f}')
    return 0


# MAIN PROGRAM
if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
