# Voice Builder Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** `tools/fbvbuild.py` builds a 32-bit ProVoice speech font (`<NAME>.DLL` + `.INI`) from a phone-aligned speech corpus in the CMU ARCTIC layout, first for `C:\Users\abart\Desktop\cmu_us_bdl_arctic`.

**Architecture:** Each transcript goes through the donor voice's own front-end (`speak -t`, new), and the resulting ProVoice phoneme string is DP-aligned to the TextGrid phones. ZFF pitch marks (the user's `get_pitchmarks.py`, moved and fixed) cut voiced speech into periods. For every phoneme pair a->b one scored corpus token supplies both demi-diphone halves (L = mid a -> boundary, R = boundary -> mid b). Gaps are filled from the donor's own list sharing, then the nearest phoneme. The units are resampled, level-matched, quantized and packed with the donor's rules/dictionary resources by `fbvconv.write_pe`, then rendered by the real engine as a check.

**Tech Stack:** Python 3.13 (64-bit), numpy 2.4, scipy 1.17, soundfile (all installed); C (MinGW-w64 32-bit) for one test-tool flag; `unittest`.

**Spec:** `docs/superpowers/specs/2026-10-03-voice-builder-design.md`. Read it first.

## Global Constraints

- The engine (`src/`, `include/`, `standalone/`) is not touched. `sh build.sh` must still print `IDENTICAL` for both suites.
- Never write into a voice folder that already exists: `dist/`, `test32/`, `build/standalone/` are refused as output locations. Every file the builder writes is first removed if it exists, so a hard link is never written through.
- No new Python packages. Imports allowed: numpy, scipy, soundfile, and the standard library.
- Output formats: `--rate 8000|11025|22050` (default 22050), `--bits 8|16` (default 16).
- Donor default: `dist/Voices/ESNA2K6.DLL`. Its 47 symbols: `$ i I + ! E @ ^ % a U u o c R Y e O A L & l m n N y r w b d g v D z Z f H s S h P p T t X K k`.
- Edit C files with the Edit tool, never sed or a heredoc (AGENTS.md: they mangle `\n` and `\\`).
- Tools are flat scripts in `tools/` that import each other by bare name (`from fbvconv import ...`). Each has a module docstring with usage. Comments explain *why*.
- Run the Python tests from the project root: `python -m unittest discover -s tools -p "test_fbvbuild.py" -v`.
- Commit messages end with a blank line and `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`. Work on branch `develop`.

### Facts measured while planning (do not re-derive)

- `TextToPhonetics(scb, text, 1)` on ESNA2K6:
  - `Author of the danger trail.` -> `\'cH&%vD%d\'endZ&Tr\'eL`
  - `Church judge.` -> `TS\'RTSdZ\'^dZ`

  Mode 1 output holds only phoneme symbols and stress marks `\'` `\"` `\-`. CH comes out as `TS` and JH as `dZ`.
- The pitch field is a period in samples at the font rate. The rendered median F0 is 0.94 x rate / field, consistently across 7 fonts (declination lowers the median). The builder sets `pitch = round(0.94 * rate / speaker_median_f0)`.
- ESNA2K6 voiced records:
  - Records are contiguous slices of the recording, one period each.
  - The largest sample sits at 10% of the record (median).
  - `len2` (bytes, from the record end) is 0.29 x len.
  - Every record has flag 0x04. Voiced records add 0x80, the first record of a list adds 0x2000, the last adds 0x100.
- `$` lists are digital zeros: 10 records of `round(0.01*rate)` samples, flags 0x04. The engine starts every utterance with prev = `$`, and plays `L[a][$]`, `R[a][$]` before a pause or the end and `R[$][b]` after a pause.
- The header is 7 u32 at offset 0: flags (ESNA 0x12), P, rate, bits, pitch, 0, 2. The symbol list follows at offset 28, newline-separated, NUL-terminated.

### Deviations from the spec (decided while planning)

- `$` lists are digital silence (the donor's practice), not corpus room tone.
- A candidate half needs at least 5 ms, not two periods; flaps and short stops would otherwise have no tokens.
- Utterances containing `spn` are dropped whole (7 of 1131).
- Selection and cutting live in a fourth module, `tools/fbvunits.py`, to keep `fbvbuild.py` focused.
- Caches (`phon.json`, `marks.npz`) live in `build/voicebuild/cache/<SPEAKER>/`, so builds at other rates share them.

## File Structure

| File | Responsibility |
|---|---|
| `test/speak.c` (modify) | `-t`: print `TextToPhonetics(...,1)` for each stdin line |
| `tools/get_pitchmarks.py` (moved from the root) | ZFF pitch marks, `repair()`, unchanged CLI output format |
| `tools/fbvalign.py` (new) | corpus listing, TextGrid/text reading, engine staging, `speak -t` transcription, phonetics parsing, DP alignment, CH/JH split refinement |
| `tools/fbvunits.py` (new) | phoneme features, cut points, records, phase calibration, features/stats, scoring, selection, gap filling |
| `tools/fbvbuild.py` (new) | resource packing, CLI, caching, font/INI writing, render check, report |
| `tools/test_fbvbuild.py` (new) | unit tests for all of the above |
| `README.md`, `AGENTS.md` (modify) | usage and project notes |

---

### Task 1: `speak -t` prints phonetics

**Files:**
- Modify: `test/speak.c` (header comment lines 1-8, option loop lines 36-46, insert before the `SetSpeechParameter(scb, 22, ...)` line)

**Interfaces:**
- Produces: `speak.exe -t VOICE` reads text lines from stdin and writes one line of mode-1 phonetics per input line (an empty line when the engine returns NULL), then exits 0. A voice that fails to open exits 1, as before. Parameter 22 is not set in this mode.

- [ ] **Step 1: Confirm the option is new**

Run: `grep -n "'t'" test/speak.c`
Expected: no output. Do not try `speak -t` on the old build: it would take `-t` as a voice name, fall back to the last voice, and speak `ESNA2K6` aloud.

- [ ] **Step 2: Update the header comment**

Replace lines 1-8 of `test/speak.c` with:

```c
/* Speak text aloud, or save it as a WAV file, with FBVTV32.DLL.

     speak [-o out.wav] [-p ms] VOICE text...
     speak -t VOICE < lines.txt

   -p sets the pause after each sentence (parameter 22; default 500 ms,
   -1 = the original engine's pauses).  -t prints the phonetics of each
   input line instead (TextToPhonetics mode 1: dictionary style, no
   intonation), one line out per line in; tools/fbvbuild.py uses it to
   label a speech corpus with a voice's own front-end.  The engine is
   loaded from speak.exe's own folder (then the usual DLL search path); it
   finds its voices in the Voices folder beside it. */
```

- [ ] **Step 3: Replace the option loop and usage check**

Replace:

```c
    const char *wav = NULL;
    LONG pause = 500;
    int a = 1;
    for (; a + 1 < argc && argv[a][0] == '-' && argv[a][1] && !argv[a][2]; a += 2) {
        if (argv[a][1] == 'o') wav = argv[a + 1];
        else if (argv[a][1] == 'p') pause = atol(argv[a + 1]);
        else break;
    }
    if (argc - a < 2) {
        fprintf(stderr, "usage: speak [-o out.wav] [-p ms] VOICE text...\n");
        return 2;
    }
```

with:

```c
    const char *wav = NULL;
    LONG pause = 500;
    int phon = 0, a = 1;
    while (a < argc && argv[a][0] == '-' && argv[a][1] && !argv[a][2]) {
        if (argv[a][1] == 't') { phon = 1; a++; }
        else if (a + 1 < argc && argv[a][1] == 'o') { wav = argv[a + 1]; a += 2; }
        else if (a + 1 < argc && argv[a][1] == 'p') { pause = atol(argv[a + 1]); a += 2; }
        else break;
    }
    if (argc - a < (phon ? 1 : 2)) {
        fprintf(stderr, "usage: speak [-o out.wav] [-p ms] VOICE text...\n"
                        "       speak -t VOICE < lines.txt\n");
        return 2;
    }
```

- [ ] **Step 4: Add the `-t` branch**

Insert immediately before the line `    if (SetSpeechParameter(scb, 22, pause))`:

```c
    if (phon) {
        /* parameter 22 stays unset: mode 1 is wanted exactly as the
           original engine produces it */
        static char line[8192];               /* TextToPhonetics takes < 8192 chars */
        while (fgets(line, sizeof line, stdin)) {
            line[strcspn(line, "\r\n")] = 0;
            LPSTR p = line[0] ? TextToPhonetics(scb, line, 1) : NULL;
            puts(p ? p : "");
            if (p) FreePhoneticsBuffer(p);
        }
        CloseSpeech(scb);
        free(text);
        return 0;
    }
```

- [ ] **Step 5: Build and run the oracle**

Run: `sh build.sh`
Expected: both suites print `IDENTICAL`, and the run ends with `dist/FBVTV32.DLL, dist/speak.exe updated`.

- [ ] **Step 6: Check `-t` output**

Run: `printf 'Author of the danger trail.\nChurch judge.\n\n' | dist/speak.exe -t ESNA2K6`
Expected, exactly three lines (the last empty):
```
\'cH&%vD%d\'endZ&Tr\'eL
TS\'RTSdZ\'^dZ

```
Then run `dist/speak.exe -o "$TEMP/t.wav" ESNA2K6 Hello there.`
Expected: `...t.wav: 0.x s, 22050 Hz 16-bit` (the old modes still work).

- [ ] **Step 7: Commit**

```bash
git add test/speak.c
git commit -m "speak: add -t to print a voice's phonetics for each input line

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
```

---

### Task 2: ZFF pitch marks as an importable tool, with repair

**Files:**
- Move: `get_pitchmarks.py` -> `tools/get_pitchmarks.py` (untracked user file: plain `mv`)
- Modify: `tools/get_pitchmarks.py` (rewrite as below)
- Create: `tools/test_fbvbuild.py`

**Interfaces:**
- Produces:
  - `zfr(aud, sr=16000, r=0.995, win=0.012) -> np.ndarray`: same length as `aud`, peak 1.
  - `get_pitchmarks(aud, sr=16000, r=0.995, win=None) -> np.ndarray[int64]`: sample indices with a leading 0. `win=None` estimates it.
  - `determine_good_range(pm, alpha=3.0) -> (min, max)`: unchanged.
  - `select_marks(pm) -> (best_pm, pm_min, pm_max)`: the CLI's filter.
  - `repair(marks, spans, lo=0.6, hi=1.6) -> np.ndarray[int64]`: `spans` is a list of `(start, end)` sample ranges of voiced phones.
  - CLI: `python tools/get_pitchmarks.py file.wav` prints `seconds\tf0` lines, as before.

- [ ] **Step 1: Move the file**

Run: `mv get_pitchmarks.py tools/get_pitchmarks.py`

- [ ] **Step 2: Write the failing tests**

Create `tools/test_fbvbuild.py`:

```python
"""Unit tests for the voice builder (fbvbuild.py and its modules).

    python -m unittest discover -s tools -p "test_fbvbuild.py" -v
"""
import os
import re
import struct
import subprocess
import sys
import tempfile
import unittest

import numpy as np
import soundfile as sf
from scipy.signal import lfilter

HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT = os.path.dirname(HERE)
US = '$ i I + ! E @ ^ % a U u o c R Y e O A L & l m n N y r w b d g v D z Z f H s S h P p T t X K k'.split()


def voiced_signal(sr, f0, seconds, start=0):
    """Impulse train at f0 through a 700 Hz resonance: a crude vowel.
    Returns (signal, pulse positions)."""
    n = int(sr * seconds)
    period = int(round(sr / f0))
    pulses = np.arange(start, n, period)
    exc = np.zeros(n)
    exc[pulses] = 1.0
    w = 2 * np.pi * 700 / sr
    y = lfilter([1.0], [1.0, -2 * 0.97 * np.cos(w), 0.97 ** 2], exc)
    return y / np.abs(y).max() * 0.5, pulses


class PitchMarks(unittest.TestCase):
    def test_importable_and_uses_its_argument(self):
        import get_pitchmarks as gp
        y, _ = voiced_signal(16000, 100, 0.5)
        z = gp.zfr(y, 16000)                     # the old zfr read a global `data`
        self.assertEqual(len(z), len(y))
        self.assertAlmostEqual(float(np.abs(z).max()), 1.0)

    def test_marks_follow_the_pulses(self):
        import get_pitchmarks as gp
        sr = 16000
        y, _ = voiced_signal(sr, 100, 1.0)
        pm = gp.get_pitchmarks(y, sr)
        self.assertEqual(pm[0], 0)
        inner = pm[(pm > 0.1 * sr) & (pm < 0.9 * sr)]
        d = np.diff(inner)
        self.assertLessEqual(abs(np.median(d) - 160), 1)
        self.assertGreaterEqual(np.mean(np.abs(d - 160) <= 8), 0.9)

    def test_repair_fills_a_missing_mark(self):
        import get_pitchmarks as gp
        r = gp.repair([0, 100, 200, 400, 500, 600], [(0, 700)])
        self.assertEqual(list(r), [0, 100, 200, 300, 400, 500, 600])

    def test_repair_drops_an_extra_mark(self):
        import get_pitchmarks as gp
        r = gp.repair([0, 100, 130, 200, 300, 400], [(0, 500)])
        self.assertEqual(list(r), [0, 100, 200, 300, 400])

    def test_repair_leaves_marks_outside_spans(self):
        import get_pitchmarks as gp
        r = gp.repair([5, 17, 1000, 1100, 1200, 1400, 1500], [(1000, 1600)])
        self.assertEqual(list(r), [5, 17, 1000, 1100, 1200, 1300, 1400, 1500])

    def test_cli_output_format(self):
        sr = 16000
        y, _ = voiced_signal(sr, 120, 0.5)
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, 'v.wav')
            sf.write(p, y, sr)
            out = subprocess.run([sys.executable, os.path.join(HERE, 'get_pitchmarks.py'), p],
                                 capture_output=True, text=True, check=True).stdout
        lines = out.splitlines()
        self.assertGreater(len(lines), 40)
        for ln in lines:
            self.assertRegex(ln, r'^\d+\.\d{6}\t\d+\.\d$')


if __name__ == '__main__':
    unittest.main()
```

- [ ] **Step 3: Run the tests to see them fail**

Run: `python -m unittest discover -s tools -p "test_fbvbuild.py" -v`
Expected: errors. Importing the old script runs its argument check (`usage: get_pitchmarks.py {wav_file}` then `SystemExit`), or `NameError: data` / `AttributeError: repair`.

- [ ] **Step 4: Rewrite `tools/get_pitchmarks.py`**

```python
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
```

- [ ] **Step 5: Run the tests**

Run: `python -m unittest discover -s tools -p "test_fbvbuild.py" -v`
Expected: 6 tests pass. If `test_marks_follow_the_pulses` fails, print `np.diff(inner)` and check whether ZFF yields two crossings per period (polarity) or the window estimate is off. Fix the code, not the test's tolerances.

- [ ] **Step 6: Check against the real corpus**

Run: `python tools/get_pitchmarks.py C:/Users/abart/Desktop/cmu_us_bdl_arctic/wav/arctic_a0001.wav | head -5`
Expected: five `seconds<TAB>f0` lines, and nonzero f0 values in the 90-160 Hz range once speech starts.

- [ ] **Step 7: Commit**

```bash
git add tools/get_pitchmarks.py tools/test_fbvbuild.py
git commit -m "get_pitchmarks: move to tools/, make importable, fix zfr argument, add repair

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
```

---

### Task 3: Corpus reading, engine staging and front-end transcription

**Files:**
- Create: `tools/fbvalign.py`
- Modify: `tools/test_fbvbuild.py` (append a test class)

**Interfaces:**
- Consumes: `speak.exe -t` (Task 1); `fbvconv.read_pe_resources(path) -> {(type, id): bytes}`.
- Produces (in `fbvalign`):
  - `@dataclass Seg(sym: str, t0: float, t1: float, stressed: bool=False, usable: bool=True, split: bool=False)`
  - `VOWELS: set[str]`: ProVoice vowel symbols.
  - `as_float(a) -> np.ndarray[float64]`: int16 is scaled by 1/32768, anything else is cast.
  - `list_corpus(corpus) -> list[str]`; `wav_path(corpus, uid) -> str`; `read_text(corpus, uid) -> str`
  - `read_textgrid(path, tier='phones') -> list[(float, float, str)]`
  - `parse_phonetics(s, symbols) -> list[(str, bool)]`
  - `font_dictionaries(dll) -> (kernel_name | None, default_dict_name | None)`
  - `stage_engine(engine_dir, dest)`; `copy_font(dll, voices, with_font=True)`; `fresh(path)` (remove if it exists)
  - `transcribe(speak_exe, voice, texts) -> list[str]`

- [ ] **Step 1: Write the failing tests**

Append to `tools/test_fbvbuild.py`, before the `if __name__` block:

```python
TEXTGRID = '''File type = "ooTextFile"
Object class = "TextGrid"

xmin = 0 
xmax = 0.5 
tiers? <exists> 
size = 2 
item []: 
    item [1]:
        class = "IntervalTier" 
        name = "words" 
        xmin = 0 
        xmax = 0.5 
        intervals: size = 1 
        intervals [1]:
            xmin = 0.0 
            xmax = 0.5 
            text = "hi" 
    item [2]:
        class = "IntervalTier" 
        name = "phones" 
        xmin = 0 
        xmax = 0.5 
        intervals: size = 3 
        intervals [1]:
            xmin = 0.0 
            xmax = 0.1 
            text = "" 
        intervals [2]:
            xmin = 0.1 
            xmax = 0.25 
            text = "HH" 
        intervals [3]:
            xmin = 0.25 
            xmax = 0.5 
            text = "AY1" 
'''
ENGINE = os.path.join(PROJECT, 'dist')
DONOR = os.path.join(ENGINE, 'Voices', 'ESNA2K6.DLL')


class Corpus(unittest.TestCase):
    def test_read_textgrid_phones(self):
        import fbvalign as A
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, 'x.TextGrid')
            with open(p, 'w') as f:
                f.write(TEXTGRID)
            self.assertEqual(A.read_textgrid(p), [(0.0, 0.1, ''), (0.1, 0.25, 'HH'), (0.25, 0.5, 'AY1')])
            self.assertEqual(A.read_textgrid(p, 'words'), [(0.0, 0.5, 'hi')])

    def test_list_corpus(self):
        import fbvalign as A
        with tempfile.TemporaryDirectory() as d:
            os.mkdir(os.path.join(d, 'wav'))
            for stem, exts in (('b', ('.wav', '.txt', '.TextGrid')), ('a', ('.wav', '.txt', '.TextGrid'))):
                for e in exts:
                    open(os.path.join(d, 'wav', stem + e), 'w').close()
            self.assertEqual(A.list_corpus(d), ['a', 'b'])
            os.remove(os.path.join(d, 'wav', 'b.txt'))
            with self.assertRaisesRegex(ValueError, r'^b: missing \.txt'):
                A.list_corpus(d)

    def test_parse_phonetics_mode1(self):
        import fbvalign as A
        toks = A.parse_phonetics(r"\'cH&%vD%d\'endZ&Tr\'eL", US)
        self.assertEqual(''.join(s for s, _ in toks), 'cH&%vD%dendZ&TreL')
        self.assertEqual([s for s, st in toks if st], ['c', 'e', 'e'])

    def test_parse_phonetics_skips_commands(self):
        import fbvalign as A
        toks = A.parse_phonetics(r"\116H  \^  \'cH& \^  \105H  %v \D250M ", US)
        self.assertEqual(toks, [('c', True), ('H', False), ('&', False), ('%', False), ('v', False)])

    def test_parse_phonetics_rejects_unknown(self):
        import fbvalign as A
        with self.assertRaises(ValueError):
            A.parse_phonetics('aJb', US)

    @unittest.skipUnless(os.path.isfile(DONOR), 'needs dist/ (sh build.sh)')
    def test_transcribe_with_staged_engine(self):
        import fbvalign as A
        with tempfile.TemporaryDirectory() as d:
            A.stage_engine(ENGINE, d)
            A.copy_font(DONOR, os.path.join(d, 'Voices'))
            self.assertTrue(os.path.isfile(os.path.join(d, 'Voices', 'ENNBKERN.DIC')))
            out = A.transcribe(os.path.join(d, 'speak.exe'), 'ESNA2K6',
                               ['Author of the danger trail.', 'Church judge.'])
        self.assertEqual(out, [r"\'cH&%vD%d\'endZ&Tr\'eL", r"TS\'RTSdZ\'^dZ"])

    @unittest.skipUnless(os.path.isfile(DONOR), 'needs dist/ (sh build.sh)')
    def test_font_dictionaries(self):
        import fbvalign as A
        self.assertEqual(A.font_dictionaries(DONOR), ('ENNBKERN.DIC', 'FBVN_EN.DIC'))
```

- [ ] **Step 2: Run them to see them fail**

Run: `python -m unittest discover -s tools -p "test_fbvbuild.py" -v -k Corpus`
Expected: `ModuleNotFoundError: No module named 'fbvalign'`.

- [ ] **Step 3: Write `tools/fbvalign.py` (first part)**

```python
"""Corpus reading and phone alignment for the voice builder (fbvbuild.py).

A corpus is a folder in the CMU ARCTIC layout: wav/<id>.wav with
wav/<id>.txt (the transcript) and wav/<id>.TextGrid (tiers "words" and
"phones"; phones are ARPAbet with stress digits, "" = silence, "spn" =
noise).  Every transcript goes through the donor voice's own front-end
(speak.exe -t, TextToPhonetics mode 1), so units are labelled with exactly
the ProVoice phonemes the engine will ask for; that phoneme string is then
aligned to the TextGrid's phone segments by dynamic programming (align).

The engine is 32-bit and Python here is 64-bit, so the front-end runs as a
subprocess from a staged copy (stage_engine/copy_font): the builder never
reads through, or writes into, an existing Voices folder.
"""
import configparser
import os
import re
import shutil
import subprocess
from dataclasses import dataclass

import numpy as np

from fbvconv import read_pe_resources

# ProVoice US English vowels: IY IH short-IY IX EH AE AH AX AA UH UW OW AO ER
# AY EY OY AW unstressed-ER (L, the syllabic/dark l, counts as a consonant)
VOWELS = set('i I + ! E @ ^ % a U u o c R Y e O A &'.split())


@dataclass
class Seg:
    sym: str             # ProVoice phoneme; '$' silence; '?' a TextGrid phone left unmatched
    t0: float            # start, seconds
    t1: float            # end, seconds
    stressed: bool = False
    usable: bool = True  # exact label match, not next to an alignment gap
    split: bool = False  # first of two phonemes cut from one TextGrid phone (CH, JH)


def as_float(a):
    """Samples as float64; int16 scaled to -1..1."""
    return a.astype(np.float64) / 32768.0 if a.dtype == np.int16 else a.astype(np.float64)


# ---------------------------------------------------------------- corpus

def list_corpus(corpus):
    """Utterance ids that have a .wav, .txt and .TextGrid in corpus/wav, sorted."""
    d = os.path.join(corpus, 'wav')
    if not os.path.isdir(d):
        raise ValueError(f'{corpus}: no wav folder')
    stems = {os.path.splitext(n)[0] for n in os.listdir(d)
             if n.lower().endswith(('.wav', '.txt', '.textgrid'))}
    ids = []
    for s in sorted(stems):
        missing = [e for e in ('.wav', '.txt', '.TextGrid') if not os.path.isfile(os.path.join(d, s + e))]
        if missing:
            raise ValueError(f'{s}: missing {", ".join(missing)}')
        ids.append(s)
    return ids


def wav_path(corpus, uid):
    return os.path.join(corpus, 'wav', uid + '.wav')


def read_text(corpus, uid):
    """The transcript on one line (speak -t takes one text per line)."""
    with open(os.path.join(corpus, 'wav', uid + '.txt'), encoding='latin-1') as f:
        return ' '.join(f.read().split())


_INTERVAL = re.compile(r'xmin = ([\d.]+)\s*\n\s*xmax = ([\d.]+)\s*\n\s*text = "(.*)"')


def read_textgrid(path, tier='phones'):
    """[(start, end, label)] of one interval tier of a long-format TextGrid."""
    with open(path, encoding='utf-8') as f:
        t = f.read()
    at = t.find(f'name = "{tier}"')
    if at < 0:
        raise ValueError(f'{path}: no tier "{tier}"')
    nxt = t.find('item [', at)
    return [(float(a), float(b), c) for a, b, c in _INTERVAL.findall(t[at:nxt if nxt >= 0 else len(t)])]


# ---------------------------------------------------------------- front-end

def fresh(path):
    """Remove `path` if it exists, so writing it never goes through a hard link."""
    if os.path.lexists(path):
        os.remove(path)


def font_dictionaries(dll):
    """(kernel dictionary, default dictionary) file names a font needs beside
    it: its KERNEL_DIC resource and its .INI's DefaultDictionary (None if absent)."""
    k = read_pe_resources(dll).get(('KERNEL_DIC', 100))
    kernel = k.split(b'\0')[0].decode('latin-1') if k else None
    default = None
    ini = os.path.splitext(dll)[0] + '.INI'
    if os.path.isfile(ini):
        cp = configparser.ConfigParser(interpolation=None)
        cp.read(ini, encoding='latin-1')
        default = cp.get('SpeechFont', 'DefaultDictionary', fallback=None) or None
    return kernel, default


def stage_engine(engine_dir, dest):
    """Copy FBVTV32.DLL and speak.exe from engine_dir to dest; make dest/Voices."""
    os.makedirs(os.path.join(dest, 'Voices'), exist_ok=True)
    for f in ('FBVTV32.DLL', 'speak.exe'):
        src = os.path.join(engine_dir, f)
        if not os.path.isfile(src):
            raise FileNotFoundError(f'{src} missing: run sh build.sh')
        fresh(os.path.join(dest, f))
        shutil.copyfile(src, os.path.join(dest, f))


def copy_font(dll, voices, with_font=True):
    """Copy a font's dictionaries (and, with_font, the DLL and its .INI) from
    the font's folder into `voices`."""
    src = os.path.dirname(os.path.abspath(dll))
    base = os.path.splitext(os.path.basename(dll))[0]
    files = [os.path.basename(dll), base + '.INI'] if with_font else []
    files += [n for n in font_dictionaries(dll) if n]
    for f in files:
        p = os.path.join(src, f)
        if not os.path.isfile(p):
            if f.upper().endswith('.INI'):
                continue
            raise FileNotFoundError(p)
        fresh(os.path.join(voices, f))
        shutil.copyfile(p, os.path.join(voices, f))


def transcribe(speak_exe, voice, texts):
    """Mode-1 phonetics of `texts` from one `speak -t VOICE` run (one line in,
    one line out)."""
    data = ''.join(t + '\n' for t in texts).encode('latin-1', 'replace')
    r = subprocess.run([speak_exe, '-t', voice], input=data, capture_output=True)
    if r.returncode:
        raise RuntimeError(f'{speak_exe} -t {voice} failed ({r.returncode}): '
                           f'{r.stderr.decode("latin-1").strip()}')
    lines = r.stdout.decode('latin-1').splitlines()
    if len(lines) != len(texts):
        raise RuntimeError(f'speak -t gave {len(lines)} lines for {len(texts)} texts '
                           '(is speak.exe older than the -t option? run sh build.sh)')
    return lines


_COMMAND = re.compile(r'\\[A-Za-z]?[-+]?\d*[A-Za-z^]')


def parse_phonetics(s, symbols):
    """[(symbol, stressed)] of a TextToPhonetics string.  \\' and \\" (primary,
    secondary stress) mark the next vowel stressed; \\- and other commands
    (\\116H, \\D250M, \\^) and spaces are skipped."""
    out, stress, i = [], False, 0
    while i < len(s):
        c = s[i]
        if c == '\\':
            nxt = s[i + 1:i + 2]
            if nxt in ("'", '"'):
                stress, i = True, i + 2
                continue
            if nxt == '-':
                i += 2
                continue
            m = _COMMAND.match(s, i)
            if not m:
                raise ValueError(f'unparsed command at {s[i:i + 8]!r} in {s!r}')
            i = m.end()
            continue
        if c == ' ':
            i += 1
            continue
        if c not in symbols:
            raise ValueError(f'unknown phoneme {c!r} in {s!r}')
        v = c in VOWELS
        out.append((c, stress and v))
        if v:
            stress = False
        i += 1
    return out
```

- [ ] **Step 4: Run the tests**

Run: `python -m unittest discover -s tools -p "test_fbvbuild.py" -v -k Corpus`
Expected: 7 tests pass. The two engine tests need `dist/` from Task 1.

- [ ] **Step 5: Commit**

```bash
git add tools/fbvalign.py tools/test_fbvbuild.py
git commit -m "fbvalign: corpus reading, engine staging, speak -t transcription

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
```

---

### Task 4: DP alignment of engine phonemes to TextGrid phones

**Files:**
- Modify: `tools/fbvalign.py` (append)
- Modify: `tools/test_fbvbuild.py` (append a test class)

**Interfaces:**
- Consumes: `Seg`, `VOWELS`, `as_float` (Task 3).
- Produces:
  - `align(phones, toks) -> (list[Seg], float)`: `phones` is `[(t0, t1, label)]` from `read_textgrid`; `toks` is `[(sym, stressed)]` from `parse_phonetics`. The float is the cost per engine phoneme (`inf` if no alignment).
  - `refine_splits(segs, x, sr) -> None`: moves CH/JH split points in place.
  - `MAX_COST = 0.5`.
  - `known_label(label) -> bool`; `compat_symbols() -> set[str]`.

- [ ] **Step 1: Write the failing tests**

Append to `tools/test_fbvbuild.py`:

```python
def P(*labels, step=0.1):
    """TextGrid phones at `step` second intervals."""
    return [(i * step, (i + 1) * step, l) for i, l in enumerate(labels)]


def T(s, stressed=''):
    return [(c, c in stressed) for c in s]


class Align(unittest.TestCase):
    def test_exact(self):
        import fbvalign as A
        segs, cost = A.align(P('', 'HH', 'AY1', ''), T('hY', 'Y'))
        self.assertEqual([s.sym for s in segs], ['$', 'h', 'Y', '$'])
        self.assertEqual(cost, 0)
        self.assertTrue(all(s.usable for s in segs))
        self.assertTrue(segs[2].stressed)
        self.assertAlmostEqual(segs[2].t0, 0.2)

    def test_affricate_split(self):
        import fbvalign as A
        segs, cost = A.align(P('CH', 'ER1', 'CH'), T('TSRTS'))
        self.assertEqual(cost, 0)
        self.assertEqual([s.sym for s in segs], list('TSRTS'))
        self.assertTrue(segs[0].split and not segs[1].split)
        self.assertAlmostEqual(segs[0].t1, 0.055)
        self.assertAlmostEqual(segs[1].t0, 0.055)

    def test_merge(self):
        import fbvalign as A
        segs, cost = A.align(P('B', 'AA1', 'T', 'AH0', 'L'), T('baXL'))
        self.assertEqual(cost, 0)
        self.assertEqual([s.sym for s in segs], list('baXL'))
        self.assertAlmostEqual(segs[3].t0, 0.3)
        self.assertAlmostEqual(segs[3].t1, 0.5)

    def test_engine_phoneme_without_segment(self):
        import fbvalign as A
        segs, cost = A.align(P('S', 'T', 'AA1', 'P'), T('staPs'))
        self.assertAlmostEqual(cost, 3 / 5)
        self.assertEqual([s.sym for s in segs], list('staP'))
        self.assertFalse(segs[3].usable)            # next to the gap
        self.assertTrue(segs[2].usable)

    def test_segment_without_phoneme(self):
        import fbvalign as A
        segs, cost = A.align(P('S', 'T', 'AA1', 'P'), T('saP'))
        self.assertEqual([s.sym for s in segs], list('s?aP'))
        self.assertEqual([s.usable for s in segs], [False, False, False, True])

    def test_near_substitution_is_unusable(self):
        import fbvalign as A
        segs, cost = A.align(P('IY1'), T('E'))
        self.assertEqual(cost, 1)
        self.assertFalse(segs[0].usable)

    def test_known_labels_and_symbols(self):
        import fbvalign as A
        for lab in ('', 'spn', 'AH0', 'AY1', 'CH', 'JH', 'NG', 'ZH'):
            self.assertTrue(A.known_label(lab), lab)
        self.assertFalse(A.known_label('XX1'))
        self.assertLessEqual(A.compat_symbols(), set(US))

    def test_refine_split_finds_frication(self):
        import fbvalign as A
        sr = 16000
        rng = np.random.default_rng(0)
        x = np.concatenate([rng.normal(0, 0.001, int(0.06 * sr)), rng.normal(0, 0.3, int(0.04 * sr))])
        segs = [A.Seg('T', 0.0, 0.055, split=True), A.Seg('S', 0.055, 0.1)]
        A.refine_splits(segs, x, sr)
        self.assertAlmostEqual(segs[0].t1, 0.06, delta=0.0051)
        self.assertEqual(segs[0].t1, segs[1].t0)
```

- [ ] **Step 2: Run them to see them fail**

Run: `python -m unittest discover -s tools -p "test_fbvbuild.py" -v -k Align`
Expected: `AttributeError: module 'fbvalign' has no attribute 'align'`.

- [ ] **Step 3: Append the alignment code to `tools/fbvalign.py`**

```python
# ---------------------------------------------------------------- alignment

# TextGrid phone (exact label first, then without its stress digit) -> the
# ProVoice phonemes the front-end may write for it.  ProVoice: i I + ! E @ ^
# % a U u o c R Y e O A & = IY IH short-IY IX EH AE AH AX AA UH UW OW AO ER AY
# EY OY AW unstressed-ER; L syllabic/dark l; X flap; P T K aspirated and
# p t k unaspirated stops; D H S Z h N = DH TH SH ZH HH NG.
COMPAT = {
    'AA': 'ac', 'AE': '@E', 'AH0': '%^!I&', 'AH': '^%', 'AO': 'ca', 'AW': 'A', 'AY': 'Y',
    'EH': 'E@I', 'ER0': '&R%', 'ER': 'R&', 'EY': 'eE', 'IH0': '!I%+i', 'IH': 'I!i',
    'IY0': '+i!I', 'IY': 'i+', 'OW': 'o', 'OY': 'O', 'UH': 'Uu', 'UW0': 'u%U', 'UW': 'uU',
    'B': 'bp', 'D': 'dXt', 'DH': 'Dd', 'F': 'f', 'G': 'gk', 'HH': 'h', 'K': 'Kk',
    'L': 'lL', 'M': 'm', 'N': 'n', 'NG': 'Nn', 'P': 'Pp', 'R': 'rR&', 'S': 's', 'SH': 'S',
    'T': 'TtX', 'TH': 'H', 'V': 'v', 'W': 'w', 'Y': 'y', 'Z': 'zs', 'ZH': 'Z',
}
# one TextGrid phone -> two phonemes: the engine has no affricates (CH -> TS, JH -> dZ)
SPLITS = {'CH': ('Tt', 'S'), 'JH': ('d', 'Z')}
# two TextGrid phones (exact label, base label) -> one phoneme
MERGES = {('AH0', 'L'): 'L', ('IH0', 'L'): 'L', ('AH0', 'R'): '&R', ('ER0', 'R'): '&R'}
ARPA_VOWELS = set('AA AE AH AO AW AY EH ER EY IH IY OW OY UH UW'.split())
SILENCE_LABELS = ('', 'sil', 'sp')
SUBST_NEAR, SUBST_FAR, GAP = 1, 3, 3
SPLIT_AT = 0.55       # CH/JH closure share, before refine_splits finds the frication
MAX_COST = 0.5        # per engine phoneme; worse utterances are dropped


def _base(label):
    return label.rstrip('012')


def known_label(label):
    """True for TextGrid phone labels the alignment tables cover."""
    return label in SILENCE_LABELS or label == 'spn' or label in COMPAT \
        or _base(label) in COMPAT or _base(label) in SPLITS


def compat_symbols():
    """Every ProVoice symbol the alignment tables can produce (a donor must have them all)."""
    return set(''.join(COMPAT.values())) | {c for pair in SPLITS.values() for s in pair for c in s} \
        | set(''.join(MERGES.values()))


def _subst(label, sym):
    if sym in COMPAT.get(label, COMPAT.get(_base(label), '')):
        return 0
    return SUBST_NEAR if (_base(label) in ARPA_VOWELS) == (sym in VOWELS) else SUBST_FAR


def align(phones, toks):
    """Align TextGrid phones [(t0, t1, label)] to engine phonemes
    [(sym, stressed)] -> ([Seg], cost per engine phoneme).

    Moves: TextGrid silence -> '$' (free; silence never takes a phoneme);
    1:1 (0 if the label allows the phoneme, 1 within vowels or within
    consonants, else 3); CH/JH -> two phonemes (0); AH0 L -> L and similar
    merges (0); a phone with no phoneme -> '?' (3); a phoneme with no phone
    (3).  Only exact matches stay usable, and so do not the neighbours of a gap."""
    n, m = len(phones), len(toks)
    lab = [p[2] for p in phones]
    INF = float('inf')
    D = [[INF] * (m + 1) for _ in range(n + 1)]
    back = [[None] * (m + 1) for _ in range(n + 1)]
    D[0][0] = 0.0
    for i in range(n + 1):
        for j in range(m + 1):
            d = D[i][j]
            if d == INF:
                continue
            steps = []
            if i < n and lab[i] in SILENCE_LABELS:
                steps.append((i + 1, j, 0, 'sil'))
            else:
                if i < n:
                    steps.append((i + 1, j, GAP, 'skip'))
                if j < m:
                    steps.append((i, j + 1, GAP, 'del'))
                if i < n and j < m:
                    steps.append((i + 1, j + 1, _subst(lab[i], toks[j][0]), 'match'))
                if i < n and j + 1 < m and _base(lab[i]) in SPLITS:
                    a, b = SPLITS[_base(lab[i])]
                    if toks[j][0] in a and toks[j + 1][0] in b:
                        steps.append((i + 1, j + 2, 0, 'split'))
                if i + 1 < n and j < m:
                    ok = MERGES.get((lab[i], _base(lab[i + 1])))
                    if ok and toks[j][0] in ok:
                        steps.append((i + 2, j + 1, 0, 'merge'))
            for i2, j2, c, move in steps:
                if d + c < D[i2][j2]:
                    D[i2][j2] = d + c
                    back[i2][j2] = (i, j, move, c)
    if D[n][m] == INF:
        return [], INF

    moves, i, j = [], n, m
    while (i, j) != (0, 0):
        pi, pj, move, c = back[i][j]
        moves.append((pi, pj, move, c))
        i, j = pi, pj
    moves.reverse()

    segs, bad = [], set()
    for pi, pj, move, c in moves:
        t0, t1, _ = phones[pi]
        if move == 'sil':
            segs.append(Seg('$', t0, t1))
        elif move == 'skip':
            segs.append(Seg('?', t0, t1, usable=False))
            bad.update((len(segs) - 2, len(segs)))
        elif move == 'del':
            bad.update((len(segs) - 1, len(segs)))
        elif move == 'match':
            sym, st = toks[pj]
            segs.append(Seg(sym, t0, t1, st, usable=(c == 0)))
        elif move == 'split':
            tm = t0 + SPLIT_AT * (t1 - t0)
            segs.append(Seg(toks[pj][0], t0, tm, toks[pj][1], split=True))
            segs.append(Seg(toks[pj + 1][0], tm, t1, toks[pj + 1][1]))
        else:  # merge
            sym, st = toks[pj]
            segs.append(Seg(sym, t0, phones[pi + 1][1], st))
    for k in bad:
        if 0 <= k < len(segs):
            segs[k].usable = False
    return segs, D[n][m] / max(1, m)


def refine_splits(segs, x, sr):
    """Move each CH/JH split to the frication onset: the first 5 ms frame,
    20-80% into the phone, whose energy above 3 kHz reaches half the phone's
    maximum.  Splits without such a frame keep SPLIT_AT."""
    n = int(0.005 * sr)
    freq = np.fft.rfftfreq(n, 1 / sr)
    for k in range(len(segs) - 1):
        s, nxt = segs[k], segs[k + 1]
        if not s.split:
            continue
        a, b = int(round(s.t0 * sr)), int(round(nxt.t1 * sr))
        hf = []
        for p in range(a, b - n + 1, n):
            spec = np.abs(np.fft.rfft(as_float(x[p:p + n]))) ** 2
            hf.append(float(spec[freq >= 3000].sum()))
        if not hf or max(hf) <= 0:
            continue
        top = max(hf)
        for idx, e in enumerate(hf):
            off = idx * n
            if 0.2 * (b - a) <= off <= 0.8 * (b - a) and e >= 0.5 * top:
                s.t1 = nxt.t0 = (a + off) / sr
                break
```

- [ ] **Step 4: Run the tests**

Run: `python -m unittest discover -s tools -p "test_fbvbuild.py" -v -k Align`
Expected: 8 tests pass.

- [ ] **Step 5: Align the real corpus as a smoke check**

Create the throwaway script `$TEMP/aligncheck.py` (not committed):

```python
import sys; sys.path.insert(0, 'tools')
import fbvalign as A
C = r'C:\Users\abart\Desktop\cmu_us_bdl_arctic'
US = '$ i I + ! E @ ^ % a U u o c R Y e O A L & l m n N y r w b d g v D z Z f H s S h P p T t X K k'.split()
import tempfile, os
ids = A.list_corpus(C)[:100]
with tempfile.TemporaryDirectory() as d:
    A.stage_engine('dist', d); A.copy_font('dist/Voices/ESNA2K6.DLL', os.path.join(d, 'Voices'))
    ph = A.transcribe(os.path.join(d, 'speak.exe'), 'ESNA2K6', [A.read_text(C, i) for i in ids])
costs = []
for uid, p in zip(ids, ph):
    segs, c = A.align(A.read_textgrid(os.path.join(C, 'wav', uid + '.TextGrid')), A.parse_phonetics(p, US))
    costs.append((c, uid, sum(s.usable for s in segs) / max(1, len(segs))))
costs.sort()
print('dropped (cost > 0.5):', sum(c > A.MAX_COST for c, _, _ in costs), 'of', len(costs))
print('median usable share:', sorted(u for _, _, u in costs)[len(costs) // 2])
print('worst:', costs[-5:])
```

Run: `python "$TEMP/aligncheck.py"`
Expected: at most 10 of 100 dropped, and a median usable share of at least 0.8. If not, print `[(s.sym, s.usable) for s in segs]` against the TextGrid labels for the worst ids. Add the recurring label/phoneme pairs to `COMPAT` or `MERGES`, with a comment and a test case each, and rerun.

- [ ] **Step 6: Commit**

```bash
git add tools/fbvalign.py tools/test_fbvbuild.py
git commit -m "fbvalign: DP alignment of front-end phonemes to TextGrid phones

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
```

---

### Task 5: Unit geometry (cut points, records, phase calibration)

**Files:**
- Create: `tools/fbvunits.py`
- Modify: `tools/test_fbvbuild.py` (append a test class)

**Interfaces:**
- Consumes: `Seg`, `VOWELS`, `as_float` from `fbvalign`.
- Produces (in `fbvunits`):
  - `VOICED: set[str]`; constants `CHUNK=0.009`, `MIN_F0=50`, `MAX_F0=400`, `PEAK_AT=0.10`, `MARK_AT=0.71`, `CLASS_MAX=4.0`.
  - `@dataclass Utt(uid: str, x: np.ndarray (int16), sr: int, segs: list[Seg], starts: np.ndarray (int64), feat: dict = {})`
  - `@dataclass Unit(uid: str, recs: list[(int, int, bool)], gain: (int, float, int, float), score: float, pair: (str, str), source: str='direct')`; `SILENCE: Unit` (uid `''`, source `'silence'`).
  - `phone_distance(a, b) -> float`
  - `snap(starts, t, lo, hi) -> int`; `cut_points(u, k) -> (c0, cb, c1)`
  - `span_records(starts, s, e, voiced, sr) -> list[(int, int, bool)]`
  - `phase_shift(utts) -> int`: samples to add to every start.

- [ ] **Step 1: Write the failing tests**

Append to `tools/test_fbvbuild.py`:

```python
def synthetic_utt():
    """$ (0-0.1 s), voiced 'a' at 125 Hz (0.1-0.3), noise 's' (0.3-0.45), $ (to 0.55)."""
    import fbvalign as A
    import fbvunits as U
    sr = 16000
    rng = np.random.default_rng(1)
    v, pulses = voiced_signal(sr, 125, 0.2)
    x = np.concatenate([np.zeros(1600), v, rng.normal(0, 0.06, 2400), np.zeros(1600)])
    x16 = np.round(x * 32767).astype(np.int16)
    segs = [A.Seg('$', 0.0, 0.1), A.Seg('a', 0.1, 0.3, True), A.Seg('s', 0.3, 0.45), A.Seg('$', 0.45, 0.55)]
    starts = (pulses + 1600).astype(np.int64)            # 1600, 1728, ... 4672
    return U.Utt('u1', x16, sr, segs, starts)


class Geometry(unittest.TestCase):
    def test_phone_distance(self):
        import fbvunits as U
        self.assertEqual(U.phone_distance('t', 't'), 0)
        self.assertEqual(U.phone_distance('T', 't'), 0.5)
        self.assertLess(U.phone_distance('d', 't'), U.phone_distance('d', 'S'))
        self.assertLess(U.phone_distance('i', 'I'), U.phone_distance('i', 'a'))
        self.assertGreaterEqual(U.phone_distance('a', 's'), 10)
        self.assertEqual(U.phone_distance('a', '$'), 20)

    def test_span_records_voiced(self):
        import fbvunits as U
        starts = np.array([100, 200, 300, 400], np.int64)
        r = U.span_records(starts, 100, 450, True, 16000)
        self.assertEqual(r, [(100, 200, True), (200, 300, True), (300, 400, True), (400, 450, False)])

    def test_span_records_unvoiced_chunks(self):
        import fbvunits as U
        r = U.span_records(np.array([], np.int64), 0, 500, False, 16000)   # chunk = 144
        self.assertEqual(r, [(0, 144, False), (144, 288, False), (288, 432, False), (432, 500, False)])
        r = U.span_records(np.array([], np.int64), 0, 330, False, 16000)   # rest 42 < 48: merged
        self.assertEqual(r, [(0, 144, False), (144, 330, False)])
        self.assertEqual(U.span_records(np.array([], np.int64), 5, 5, False, 16000), [])

    def test_span_records_rejects_implausible_periods(self):
        import fbvunits as U
        starts = np.array([0, 10, 1000], np.int64)         # 10 samples: 1600 Hz
        r = U.span_records(starts, 0, 1000, True, 16000)
        self.assertFalse(any(v for _, _, v in r))

    def test_cut_points(self):
        import fbvunits as U
        u = synthetic_utt()
        self.assertEqual(U.cut_points(u, 0), (1600, 1600, 3136))   # $ -> a: mid a snapped
        self.assertEqual(U.cut_points(u, 1), (3136, 4800, 6000))   # a -> s: boundary raw
        self.assertEqual(U.cut_points(u, 2), (6000, 7200, 7200))   # s -> $

    def test_phase_shift(self):
        import fbvunits as U
        u = synthetic_utt()
        u.starts = u.starts - 30                 # marks well before the pulses
        u.starts = u.starts + U.phase_shift([u])
        fr = [np.argmax(np.abs(u.x[a:b].astype(float))) / (b - a)
              for a, b in zip(u.starts[1:-2], u.starts[2:-1])]
        self.assertAlmostEqual(float(np.median(fr)), U.PEAK_AT, delta=0.03)
```

- [ ] **Step 2: Run them to see them fail**

Run: `python -m unittest discover -s tools -p "test_fbvbuild.py" -v -k Geometry`
Expected: `ModuleNotFoundError: No module named 'fbvunits'`.

- [ ] **Step 3: Write `tools/fbvunits.py` (first part)**

```python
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
```

- [ ] **Step 4: Run the tests**

Run: `python -m unittest discover -s tools -p "test_fbvbuild.py" -v -k Geometry`
Expected: 6 tests pass. In `test_cut_points`, mid(a) = 3200 sits between the starts 3136 and 3264 at equal distance, and `argmin` takes the first. If the expected tuples differ, recompute them by hand from the docstrings before changing either side.

- [ ] **Step 5: Commit**

```bash
git add tools/fbvunits.py tools/test_fbvbuild.py
git commit -m "fbvunits: cut points, period/chunk records, phase calibration

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
```

---

### Task 6: Features, scoring, selection and gap filling

**Files:**
- Modify: `tools/fbvunits.py` (append)
- Modify: `tools/test_fbvbuild.py` (append a test class)

**Interfaces:**
- Consumes: Task 5's `Utt`, `Unit`, `SILENCE`, `cut_points`, `span_records`, `phone_distance`, `VOICED`, `CLASS_MAX`.
- Produces:
  - `mfcc(x, sr, t) -> np.ndarray[12]`; `rms(x, sr, t) -> float`; `local_f0(starts, sr, t) -> float | None`
  - `@dataclass Stats(half: dict, level: dict, mean: dict, std: dict, f0: float)`
  - `phone_stats(utts) -> Stats`, which also fills each `u.feat`.
  - `W: dict` (score weights); `score(u, k, cuts, st) -> float`
  - `select(utts, st) -> (L, R)`: each is `{(a, b): Unit}` for pairs with tokens (silence halves are `SILENCE`).
  - `fill(table, side, symbols, donor) -> (table, Counter)`: `side` 0 = L, 1 = R; `donor` = `{(a, b): list index}`.

- [ ] **Step 1: Write the failing tests**

Append to `tools/test_fbvbuild.py`:

```python
class Selection(unittest.TestCase):
    def test_stats_and_features(self):
        import fbvunits as U
        u = synthetic_utt()
        st = U.phone_stats([u])
        self.assertEqual(set(st.half), {'a', 's'})
        self.assertAlmostEqual(st.half['a'], 0.1)
        self.assertAlmostEqual(st.f0, 125, delta=1)
        self.assertEqual(set(u.feat), {1, 2})
        self.assertEqual(u.feat[1][0].shape, (12,))

    def test_select_synthetic(self):
        import fbvunits as U
        u = synthetic_utt()
        st = U.phone_stats([u])
        L, R = U.select([u], st)
        self.assertEqual(set(L), {('$', 'a'), ('a', 's'), ('s', '$')})
        self.assertIs(L[('$', 'a')], U.SILENCE)
        self.assertIs(R[('s', '$')], U.SILENCE)
        recs = L[('a', 's')].recs
        self.assertTrue(all(v for _, _, v in recs[:-1]))
        self.assertEqual(recs[-1], (4672, 4800, False))     # last pulse 4672; 4800 is no start
        self.assertEqual(recs[0][0], 3136)
        self.assertTrue(all(r[1] == n[0] for r, n in zip(recs, recs[1:])))   # contiguous
        self.assertTrue(all(not v for _, _, v in R[('a', 's')].recs))
        self.assertEqual(R[('a', 's')].recs[0][0], 4800)
        self.assertEqual(R[('$', 'a')].recs[0], (1600, 1728, True))
        s0, g0, s1, g1 = L[('a', 's')].gain
        self.assertEqual((s0, s1), (3136, 6000))
        self.assertAlmostEqual(g0, 1.0)

    def test_fill(self):
        import fbvunits as U
        syms = ['$', 'a', 's', 't']
        u1 = U.Unit('x', [(0, 10, False)], (0, 1.0, 10, 1.0), 1.0, ('a', 's'))
        u2 = U.Unit('x', [(10, 20, False)], (10, 1.0, 20, 1.0), 2.0, ('a', '$'))
        table = {('a', 's'): u1, ('a', '$'): u2, ('$', 'a'): U.SILENCE}
        donor = {(a, b): 10 * i + j for i, a in enumerate(syms) for j, b in enumerate(syms)}
        donor[('a', 't')] = donor[('a', 's')]          # the donor shares these two lists
        out, n = U.fill(table, 0, syms, donor)
        self.assertEqual(len(out), 16)
        self.assertEqual(out[('a', 't')].source, 'donor')
        self.assertEqual(out[('a', 't')].recs, u1.recs)
        self.assertEqual(out[('a', 'a')].source, 'fallback')    # nearest context too far
        self.assertEqual(out[('a', 'a')].recs, u1.recs)         # best-scoring a half
        self.assertIs(out[('s', 'a')], U.SILENCE)               # no s units at all
        self.assertIs(out[('$', 's')], U.SILENCE)
        self.assertEqual(n['direct'], 2)

    def test_fill_by_class(self):
        import fbvunits as U
        syms = ['$', 'a', 'd', 't']
        u1 = U.Unit('x', [(0, 10, False)], (0, 1.0, 10, 1.0), 1.0, ('a', 'd'))
        out, _ = U.fill({('a', 'd'): u1}, 0, syms, {})
        self.assertEqual(out[('a', 't')].source, 'class')        # d stands in for t
```

- [ ] **Step 2: Run them to see them fail**

Run: `python -m unittest discover -s tools -p "test_fbvbuild.py" -v -k Selection`
Expected: `AttributeError: module 'fbvunits' has no attribute 'phone_stats'`.

- [ ] **Step 3: Append the selection code to `tools/fbvunits.py`**

```python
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
```

- [ ] **Step 4: Run all tests**

Run: `python -m unittest discover -s tools -p "test_fbvbuild.py" -v`
Expected: all tests pass (Tasks 2–6).

- [ ] **Step 5: Commit**

```bash
git add tools/fbvunits.py tools/test_fbvbuild.py
git commit -m "fbvunits: token scoring, demi-diphone selection, donor-guided gap filling

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
```

---

### Task 7: Packing units into font resources

**Files:**
- Create: `tools/fbvbuild.py` (packing part)
- Modify: `tools/test_fbvbuild.py` (append a test class)

**Interfaces:**
- Consumes: `Utt`, `Unit`, `SILENCE`, `MARK_AT` (fbvunits); `as_float` (fbvalign); `write_pe`, `read_pe_resources` (fbvconv).
- Produces (in `fbvbuild`):
  - `font_symbols(hdr) -> list[str]`; `donor_tables(res, symbols) -> (dict, dict)`
  - `pitch_field(rate, f0) -> int`
  - `resample(x, sr, rate) -> np.ndarray[float64]`
  - `unit_audio(u, y, ratio) -> list[(np.ndarray, bool)]`
  - `quantize(y, bits) -> bytes`
  - `pack(donor, L, R, utts, rate, bits, pitch, description, ref_level) -> (res, info)`: `info` has keys `lists`, `records`, `pcm`, `gain`, `empty`.
  - `TARGET_RMS = 0.11`

- [ ] **Step 1: Write the failing tests**

Append to `tools/test_fbvbuild.py`:

```python
def fake_donor():
    hdr = struct.pack('<7I', 0x16, 3, 11025, 8, 50, 0, 2) + b'$\na\ns\n\0'
    return {('SPEECH_HDR', 256): hdr, ('DEMI', 258): struct.pack('<18I', *range(18)),
            ('INST', 400): b'\0' * 16, ('PCMD', 500): b'\0', ('DELTA_TABLE', 1): b'xx',
            ('RULE', 300): b'rules', (10, 'VERSIONNUMBER'): b'\x02\x00\x01\x00\x00\x00Old voice.',
            (10, 'NUMINSTRESOURCES'): b'\x01\x00', (10, 'NUMPCMRESOURCES'): b'\x01\x00'}


def inst_lists(res):
    inst = res[('INST', 400)]
    recs = [struct.unpack_from('<4I', inst, 16 * i) for i in range(len(inst) // 16)]
    demi = struct.unpack(f'<{len(res[("DEMI", 258)]) // 4}I', res[('DEMI', 258)])
    lists = {}
    for i in set(demi):
        out, j = [], i
        while True:
            out.append(recs[j])
            j += 1
            if recs[j - 1][0] & 0x100:
                break
        lists[i] = out
    return demi, lists


class Packing(unittest.TestCase):
    def setUp(self):
        import fbvunits as U
        sr = 16000
        t = np.arange(int(0.5 * sr)) / sr
        x = np.round(0.25 * np.sin(2 * np.pi * 200 * t) * 32767).astype(np.int16)
        self.utt = U.Utt('u1', x, sr, [], np.array([], np.int64))
        uv = U.Unit('u1', [(1600, 1760, True), (1760, 1920, True)], (1600, 1.0, 1920, 1.0), 0.0, ('a', 's'))
        uu = U.Unit('u1', [(4800, 4944, False)], (4800, 1.0, 4944, 1.0), 0.0, ('a', 's'))
        syms = ['$', 'a', 's']
        self.L = {(a, b): U.SILENCE for a in syms for b in syms}
        self.R = dict(self.L)
        self.L[('a', 's')] = uv
        self.L[('a', 'a')] = U.Unit(**{**uv.__dict__, 'source': 'donor'})   # same audio, other source
        self.R[('a', 's')] = uu

    def pack(self, bits=16):
        import fbvbuild as B
        return B.pack(fake_donor(), self.L, self.R, [self.utt], 22050, bits, 200, 'Test voice.', 0.1)

    def test_header_and_copied_resources(self):
        res, info = self.pack()
        h = res[('SPEECH_HDR', 256)]
        self.assertEqual(struct.unpack_from('<7I', h), (0x12, 3, 22050, 16, 200, 0, 2))
        self.assertEqual(h[28:], b'$\na\ns\n\0')
        self.assertNotIn(('DELTA_TABLE', 1), res)
        self.assertEqual(res[('RULE', 300)], b'rules')
        self.assertEqual(res[(10, 'VERSIONNUMBER')], b'\x02\x00\x01\x00\x00\x00Test voice.')
        self.assertAlmostEqual(info['gain'], 1.1)

    def test_lists(self):
        res, info = self.pack()
        demi, lists = inst_lists(res)
        self.assertEqual(len(demi), 18)
        self.assertEqual(demi[0], 0)                         # L[$][$]: silence, first
        sil = lists[0]
        self.assertEqual(len(sil), 10)
        self.assertTrue(all(r[1] == 440 for r in sil))       # 220 samples x 2 bytes
        self.assertEqual(demi[1 * 3 + 2], demi[1 * 3 + 1])   # L[a][s] and L[a][a] share a list
        for recs in lists.values():
            self.assertTrue(recs[0][0] & 0x2000)
            self.assertTrue(all(not (r[0] & 0x2000) for r in recs[1:]))
            self.assertTrue(all(r[0] & 0x04 for r in recs))
        voiced = lists[demi[1 * 3 + 2]]
        self.assertEqual([r[0] for r in voiced], [0x2084, 0x184])
        for f, ln, off, l2 in voiced:
            self.assertEqual(ln % 2, 0)
            self.assertEqual(l2 % 2, 0)
            self.assertAlmostEqual(l2 / ln, 0.29, delta=0.02)
            self.assertAlmostEqual(ln / 2, 220.5, delta=1)
        unv = lists[demi[9 + 1 * 3 + 2]]                     # R[a][s]
        self.assertEqual([r[0] for r in unv], [0x2104])
        self.assertEqual(unv[0][3], 0)
        pcm = np.frombuffer(res[('PCMD', 500)], '<i2')
        self.assertLess(int(np.abs(pcm.astype(int)).max()), 32767)
        self.assertEqual(info['lists'], 3)

    def test_eight_bit(self):
        res, _ = self.pack(bits=8)
        demi, lists = inst_lists(res)
        self.assertTrue(all(r[1] == 220 for r in lists[0]))
        pcm = np.frombuffer(res[('PCMD', 500)], np.uint8)
        self.assertEqual(int(pcm[0]), 128)
        self.assertTrue(0 < pcm.min() and pcm.max() < 255)

    def test_pe_round_trip(self):
        from fbvconv import write_pe, read_pe_resources
        res, _ = self.pack()
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, 'T.DLL')
            write_pe(res, p)
            self.assertEqual(read_pe_resources(p), res)

    def test_pitch_field_and_symbols(self):
        import fbvbuild as B
        self.assertEqual(B.pitch_field(22050, 100.7), 206)      # ESNA2K6: field 205 renders 100.7 Hz
        self.assertEqual(B.font_symbols(fake_donor()[('SPEECH_HDR', 256)]), ['$', 'a', 's'])
```

- [ ] **Step 2: Run them to see them fail**

Run: `python -m unittest discover -s tools -p "test_fbvbuild.py" -v -k Packing`
Expected: `ModuleNotFoundError: No module named 'fbvbuild'`.

- [ ] **Step 3: Write `tools/fbvbuild.py` (packing part)**

```python
"""Build a 32-bit ProVoice speech font from a phone-aligned speech corpus.

  python tools/fbvbuild.py CORPUS [--name NAME] [--rate 22050] [--bits 16]
                           [--donor dist/Voices/ESNA2K6.DLL] [--engine dist]
                           [--out build/voicebuild]

CORPUS is a folder in the CMU ARCTIC layout (wav/<id>.wav, .txt, .TextGrid).
The font's front-end (letter-to-sound rules, dictionaries, mouth shapes,
stress prosody) is the donor's; its demi-diphone units are cut from the
corpus (fbvalign: labels and alignment; get_pitchmarks: ZFF pitch marks;
fbvunits: selection and cutting).  The result goes to <out>/<NAME>/: the
font and its .INI in Voices\\ with the donor's dictionaries, a copy of the
engine and speak.exe to try it, check renders in wav\\, and report.txt.
Design: docs/superpowers/specs/2026-10-03-voice-builder-design.md
"""
from collections import defaultdict
from fractions import Fraction
import struct

import numpy as np
from scipy.signal import resample_poly

from fbvalign import as_float
from fbvunits import MARK_AT

TARGET_RMS = 0.11        # median vowel level (ESNA2K6's vowels: about 3600/32768)
PEAK_MAX = 0.97          # no sample reaches full scale
DONOR_OWN = ('SPEECH_HDR', 'DEMI', 'INST', 'PCMD', 'DELTA_TABLE')


def font_symbols(hdr):
    """Phoneme symbols of a SPEECH_HDR (after the 7 u32 header fields)."""
    syms = hdr[28:].split(b'\0')[0].decode('latin-1').split('\n')
    if syms and syms[-1] == '':
        syms.pop()
    return syms


def donor_tables(res, symbols):
    """The donor's DEMI as two {(a, b): list index} tables (L, R)."""
    P = len(symbols)
    d = struct.unpack(f'<{2 * P * P}I', res[('DEMI', 258)])
    L = {(a, b): d[i * P + j] for i, a in enumerate(symbols) for j, b in enumerate(symbols)}
    R = {(a, b): d[P * P + i * P + j] for i, a in enumerate(symbols) for j, b in enumerate(symbols)}
    return L, R


def pitch_field(rate, f0):
    """SPEECH_HDR base pitch (a period in samples) whose rendered median F0 is
    f0: across First Byte's fonts the median comes out at 0.94 rate / field
    (the engine's declination lowers it)."""
    return int(round(0.94 * rate / f0))


def resample(x, sr, rate):
    """Whole utterance to the font rate (polyphase, anti-aliased), as float."""
    f = Fraction(rate, sr)
    return resample_poly(as_float(x), f.numerator, f.denominator)


def unit_audio(u, y, ratio):
    """A unit's records at the font rate, gain ramp applied:
    [(float samples, voiced)].  y: its utterance resampled; ratio: font/source rate."""
    s0, g0, s1, g1 = u.gain
    out = []
    for a, b, v in u.recs:
        q0, q1 = int(round(a * ratio)), int(round(b * ratio))
        seg = y[q0:q1]
        if not len(seg):
            continue
        t = np.linspace(a, b, len(seg), endpoint=False)
        g = g0 + (g1 - g0) * np.clip((t - s0) / max(1, s1 - s0), 0, 1)
        out.append((seg * g, v))
    return out


def quantize(y, bits):
    if bits == 16:
        return np.clip(np.round(y * 32767), -32767, 32767).astype('<i2').tobytes()
    return (np.clip(np.round(y * 127), -127, 127) + 128).astype(np.uint8).tobytes()


def _key(u):
    return (u.uid, tuple(u.recs), u.gain)


def pack(donor, L, R, utts, rate, bits, pitch, description, ref_level):
    """Font resources: the donor's (minus its units) plus SPEECH_HDR, DEMI,
    INST and PCMD built from the L/R tables.  Units with the same audio share
    one INST list; silence is list 0, as in First Byte's fonts.  One overall
    gain brings the median vowel level ref_level to TARGET_RMS, capped so no
    sample reaches full scale."""
    hdr = donor[('SPEECH_HDR', 256)]
    symbols = font_symbols(hdr)
    audio = {}
    by_uid = defaultdict(list)
    for T in (L, R):
        for u in T.values():
            if u.uid and _key(u) not in audio:
                audio[_key(u)] = None
                by_uid[u.uid].append(u)
    for ut in utts:
        if ut.uid in by_uid:
            y = resample(ut.x, ut.sr, rate)
            for u in by_uid[ut.uid]:
                audio[_key(u)] = unit_audio(u, y, rate / ut.sr)
    peak = max((float(np.abs(s).max()) for recs in audio.values() for s, _ in recs), default=1.0)
    gain = min(TARGET_RMS / ref_level, PEAK_MAX / peak)

    bps = bits // 8
    pcm, inst, index = bytearray(), [], {}

    def emit(recs):                      # [(bytes, voiced, samples)] -> list index
        first = len(inst)
        for i, (data, v, n) in enumerate(recs):
            fl = 0x04 | (0x80 if v else 0) | (0x2000 if i == 0 else 0) | (0x100 if i == len(recs) - 1 else 0)
            l2 = int(round((1 - MARK_AT) * n)) * bps if v else 0
            inst.append(struct.pack('<4I', fl, n * bps, len(pcm), l2))
            pcm.extend(data)
        return first

    n_sil = int(round(0.01 * rate))
    index['silence'] = emit([(quantize(np.zeros(n_sil), bits), False, n_sil)] * 10)
    demi, empty = [], 0
    for T in (L, R):
        for a in symbols:
            for b in symbols:
                u = T[(a, b)]
                k = _key(u) if u.uid else 'silence'
                if k not in index:
                    recs = [(quantize(s * gain, bits), v, len(s)) for s, v in audio[k]]
                    if recs:
                        index[k] = emit(recs)
                    else:                # every record shorter than a sample at this rate
                        index[k] = index['silence']
                        empty += 1
                demi.append(index[k])
    if any(i >= len(inst) for i in demi):            # the engine reads 0xFFFF as "play nothing"
        raise RuntimeError('DEMI refers past the INST records')

    out = {k: v for k, v in donor.items() if k[0] not in DONOR_OWN}
    h = bytearray(hdr)
    struct.pack_into('<I', h, 0, struct.unpack_from('<I', h, 0)[0] & ~0x4)   # no DELTA_TABLE
    struct.pack_into('<3I', h, 8, rate, bits, pitch)
    out[('SPEECH_HDR', 256)] = bytes(h)
    out[('DEMI', 258)] = struct.pack(f'<{len(demi)}I', *demi)
    out[('INST', 400)] = b''.join(inst)
    out[('PCMD', 500)] = bytes(pcm)
    out[(10, 'NUMINSTRESOURCES')] = struct.pack('<H', 1)
    out[(10, 'NUMPCMRESOURCES')] = struct.pack('<H', 1)
    ver = out.get((10, 'VERSIONNUMBER'))
    if ver:
        out[(10, 'VERSIONNUMBER')] = ver[:6] + description.encode('latin-1')
    return out, dict(lists=len(set(demi)), records=len(inst), pcm=len(pcm), gain=gain, empty=empty)
```

- [ ] **Step 4: Run all tests**

Run: `python -m unittest discover -s tools -p "test_fbvbuild.py" -v`
Expected: all pass. `test_header_and_copied_resources` expects the gain `min(0.11/0.1, 0.97/0.25) = 1.1`.

- [ ] **Step 5: Commit**

```bash
git add tools/fbvbuild.py tools/test_fbvbuild.py
git commit -m "fbvbuild: pack demi-diphone units into SPEECH_HDR/DEMI/INST/PCMD

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
```

---

### Task 8: The builder CLI, check renders and report; build BDL

**Files:**
- Modify: `tools/fbvbuild.py` (append the pipeline and `main`)
- Modify: `tools/test_fbvbuild.py` (append a test class)

**Interfaces:**
- Consumes: everything above. `get_pitchmarks.get_pitchmarks`, `get_pitchmarks.repair`; `fbvalign.{list_corpus, wav_path, read_text, read_textgrid, parse_phonetics, align, refine_splits, MAX_COST, known_label, compat_symbols, stage_engine, copy_font, font_dictionaries, transcribe, fresh}`; `fbvunits.{Utt, VOICED, phase_shift, phone_stats, select, fill, VOWELS}`; `fbvconv.{write_pe, read_pe_resources}`.
- Produces:
  - `check_out(path)`: raises `SystemExit` inside `dist/`, `test32/` or `build/standalone/`.
  - `speaker_tag(corpus) -> str`; `SUFFIX` dict.
  - `median_f0(y, sr) -> float`
  - `main(argv=None) -> int`: 0 when the check passes, 1 otherwise.

- [ ] **Step 1: Write the failing tests**

Append to `tools/test_fbvbuild.py`:

```python
class Cli(unittest.TestCase):
    def test_refuses_voice_folders(self):
        import fbvbuild as B
        for p in ('dist', 'dist/Voices', 'test32/Voice32', 'build/standalone/Voices'):
            with self.assertRaises(SystemExit):
                B.check_out(os.path.join(PROJECT, p))
        B.check_out(os.path.join(PROJECT, 'build', 'voicebuild'))

    def test_speaker_tag_and_names(self):
        import fbvbuild as B
        self.assertEqual(B.speaker_tag(r'C:\x\cmu_us_bdl_arctic'), 'BDL')
        self.assertEqual(B.speaker_tag('/data/My Voice!'), 'MYVO')
        self.assertEqual(B.SUFFIX[(22050, 16)], '_2K6')
        self.assertEqual(B.SUFFIX[(11025, 8)], '_1K8')

    def test_median_f0(self):
        import fbvbuild as B
        y, _ = voiced_signal(22050, 110, 1.0)
        self.assertAlmostEqual(B.median_f0(y, 22050), 110, delta=2)
```

- [ ] **Step 2: Run them to see them fail**

Run: `python -m unittest discover -s tools -p "test_fbvbuild.py" -v -k Cli`
Expected: `AttributeError: module 'fbvbuild' has no attribute 'check_out'`.

- [ ] **Step 3: Append the pipeline to `tools/fbvbuild.py`**

Extend the imports at the top of the file to:

```python
from collections import Counter, defaultdict
from fractions import Fraction
import argparse
import json
import os
import re
import struct
import subprocess
import sys

import numpy as np
import soundfile as sf
from scipy.signal import resample_poly

import fbvalign as A
import fbvunits as U
from fbvalign import as_float
from fbvconv import read_pe_resources, write_pe
from fbvunits import MARK_AT
from get_pitchmarks import get_pitchmarks, repair
```

Then append:

```python
# ---------------------------------------------------------------- pipeline

PROJECT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# folders that hold (or hard-link to) the real voices: never an output
PROTECTED = [os.path.join(PROJECT, p) for p in ('dist', 'test32', os.path.join('build', 'standalone'))]
SUFFIX = {(22050, 16): '_2K6', (11025, 8): '_1K8', (11025, 16): '_1K6', (22050, 8): '_2K8',
          (8000, 8): '_8K8', (8000, 16): '_8K6'}
RATE_NAME = {8000: '8kHz', 11025: '11kHz', 22050: '22kHz'}
HARVARD = ['The birch canoe slid on the smooth planks.', 'Glue the sheet to the dark blue background.',
           "It's easy to tell the depth of a well.", 'These days a chicken leg is a rare dish.',
           'Rice is often served in round bowls.']
N_HELD_OUT = 10


def check_out(path):
    p = os.path.normcase(os.path.abspath(path))
    for q in PROTECTED:
        q = os.path.normcase(os.path.abspath(q))
        if p == q or p.startswith(q + os.sep):
            raise SystemExit(f'{path}: inside {q}, which holds real voices; choose another --out')


def speaker_tag(corpus):
    """BDL for cmu_us_bdl_arctic, else the folder name's first 4 letters/digits."""
    base = os.path.basename(os.path.normpath(corpus))
    m = re.match(r'cmu_us_(\w+?)_arctic', base, re.I)
    return re.sub(r'[^A-Za-z0-9]', '', m.group(1) if m else base).upper()[:4] or 'VOIC'


def median_f0(y, sr):
    """Median autocorrelation F0 of the energetic 40 ms frames of y."""
    y = np.asarray(y, float)
    n, f = int(0.04 * sr), []
    hop = n // 2
    frames = [y[i:i + n] for i in range(0, len(y) - n, hop)]
    e = np.array([np.sum(fr ** 2) for fr in frames])
    if not len(e) or not np.any(e > 0):
        return 0.0
    th = 0.1 * np.median(e[e > 0])
    lo, hi = int(sr / 400), int(sr / 50)
    for fr, en in zip(frames, e):
        if en < th:
            continue
        s = fr - fr.mean()
        ac = np.correlate(s, s, 'full')[n - 1:]
        T = lo + int(np.argmax(ac[lo:hi]))
        if ac[T] > 0.5 * ac[0]:
            f.append(sr / T)
    return float(np.median(f)) if f else 0.0


def phonetics(corpus, ids, cache, engine, donor):
    """Cached mode-1 phonetics of every transcript ({uid: string})."""
    path = os.path.join(cache, 'phon.json')
    tag = os.path.basename(donor).upper()
    have = {}
    if os.path.isfile(path):
        with open(path, encoding='utf-8') as f:
            have = json.load(f)
    if have.get('_donor') != tag or not all(i in have for i in ids):
        fe = os.path.join(cache, 'frontend')
        A.stage_engine(engine, fe)
        A.copy_font(donor, os.path.join(fe, 'Voices'))
        voice = os.path.splitext(tag)[0]
        print(f'front-end: {len(ids)} transcripts through {voice}')
        lines = A.transcribe(os.path.join(fe, 'speak.exe'), voice, [A.read_text(corpus, i) for i in ids])
        have = dict(zip(ids, lines), _donor=tag)
        A.fresh(path)
        with open(path, 'w', encoding='utf-8') as f:
            json.dump(have, f, indent=0)
    return have


def pitch_marks(corpus, ids, cache):
    """Cached raw ZFF marks of every utterance ({uid: int64 array})."""
    path = os.path.join(cache, 'marks.npz')
    have = {}
    if os.path.isfile(path):
        with np.load(path) as z:                 # closed again before the file is rewritten
            have = {k: z[k] for k in z.files}
    todo = [i for i in ids if i not in have]
    for n, uid in enumerate(todo):
        if n % 100 == 0:
            print(f'pitch marks: {n}/{len(todo)}')
        x, sr = sf.read(A.wav_path(corpus, uid), dtype='int16')
        have[uid] = get_pitchmarks(as_float(x), sr)
    if todo:
        A.fresh(path)
        np.savez(path, **have)
    return have


def load(corpus, ids, phon, marks, symbols):
    """Aligned utterances with repaired pitch marks, and the dropped ones."""
    utts, dropped, sr0 = [], [], None
    for uid in ids:
        phones = A.read_textgrid(os.path.join(corpus, 'wav', uid + '.TextGrid'))
        unknown = sorted({p[2] for p in phones if not A.known_label(p[2])})
        if unknown:
            raise ValueError(f'{uid}: phone labels the alignment tables do not cover: {unknown}')
        if any(p[2] == 'spn' for p in phones):
            dropped.append((uid, 'spn (noise) in the TextGrid'))
            continue
        segs, cost = A.align(phones, A.parse_phonetics(phon[uid], symbols))
        if cost > A.MAX_COST:
            dropped.append((uid, f'alignment cost {cost:.2f}'))
            continue
        x, sr = sf.read(A.wav_path(corpus, uid), dtype='int16')
        if x.ndim != 1:
            raise ValueError(f'{uid}: not mono')
        sr0 = sr0 or sr
        if sr != sr0:
            raise ValueError(f'{uid}: {sr} Hz, the corpus is {sr0} Hz')
        A.refine_splits(segs, x, sr)
        spans = [(int(s.t0 * sr), int(s.t1 * sr)) for s in segs if s.sym in U.VOICED]
        utts.append(U.Utt(uid, x, sr, segs, repair(marks[uid], spans)))
    return utts, dropped


def write_font(font_dir, name, res, description, donor, engine):
    """<font_dir>/Voices/<name>.DLL + .INI + the donor's dictionaries, and the
    engine and speak.exe beside Voices.  Returns the font path."""
    check_out(font_dir)
    A.stage_engine(engine, font_dir)
    voices = os.path.join(font_dir, 'Voices')
    path = os.path.join(voices, name + '.DLL')
    A.fresh(path)
    write_pe(res, path)
    if read_pe_resources(path) != res:
        raise RuntimeError(f'{path}: PE round trip mismatch')
    A.copy_font(donor, voices, with_font=False)
    _, default = A.font_dictionaries(donor)
    ini = os.path.join(voices, name + '.INI')
    A.fresh(ini)
    with open(ini, 'w', encoding='latin-1') as f:
        f.write('[SpeechFont]\n')
        if default:
            f.write(f'DefaultDictionary={default}\n')
        f.write(f'Description={description}\n')
    return path


def render_check(font_dir, name, sentences, bits, target_f0):
    """Render `sentences` with the new font; returns the check results."""
    speak = os.path.join(font_dir, 'speak.exe')
    wdir = os.path.join(font_dir, 'wav')
    os.makedirs(wdir, exist_ok=True)
    errors, audio, clipped, sr = [], [], 0, None
    for i, text in enumerate(sentences):
        path = os.path.join(wdir, f'check{i:02d}.wav')
        A.fresh(path)
        r = subprocess.run([speak, '-o', path, name, text], capture_output=True)
        if r.returncode:
            errors.append(f'{text!r}: {r.stderr.decode("latin-1").strip()}')
            continue
        y, sr = sf.read(path, dtype='int16')
        if not len(y):
            errors.append(f'{text!r}: no audio')
            continue
        top = 32767 if bits == 16 else 32512       # 8-bit 255 reads as 32512
        clipped += int(np.sum((y <= -32767) | (y >= top)))
        audio.append(as_float(y))
    f0 = median_f0(np.concatenate(audio), sr) if audio else 0.0
    ok_f0 = target_f0 > 0 and abs(f0 / target_f0 - 1) <= 0.05
    return dict(errors=errors, rendered=len(audio), total=len(sentences), clipped=clipped,
                f0=f0, ok=not errors and not clipped and ok_f0)


def held_out(utts, L, R, corpus):
    """Transcripts of utterances no chosen unit comes from (the least used if
    fewer than N_HELD_OUT are unused)."""
    used = Counter(u.uid for T in (L, R) for u in T.values() if u.uid)
    order = sorted((used[u.uid], u.uid) for u in utts)
    return [A.read_text(corpus, uid) for _, uid in order[:N_HELD_OUT]], sum(1 for n, _ in order if n == 0)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('corpus', help='folder with wav/<id>.wav, .txt, .TextGrid')
    ap.add_argument('--name', help='font name, 1-8 characters A-Z 0-9 _ (default e.g. BDL_2K6)')
    ap.add_argument('--rate', type=int, default=22050, choices=(8000, 11025, 22050))
    ap.add_argument('--bits', type=int, default=16, choices=(8, 16))
    ap.add_argument('--donor', default=os.path.join(PROJECT, 'dist', 'Voices', 'ESNA2K6.DLL'),
                    help='font whose front-end (rules, dictionaries, prosody) the new font uses')
    ap.add_argument('--engine', default=os.path.join(PROJECT, 'dist'),
                    help='folder with FBVTV32.DLL and a speak.exe that has -t')
    ap.add_argument('--out', default=os.path.join(PROJECT, 'build', 'voicebuild'))
    a = ap.parse_args(argv)

    check_out(a.out)
    tag = speaker_tag(a.corpus)
    name = (a.name or tag + SUFFIX[(a.rate, a.bits)]).upper()
    if not re.fullmatch(r'[A-Z0-9_]{1,8}', name):
        raise SystemExit(f'font name {name!r}: 1-8 characters A-Z 0-9 _')
    cache = os.path.join(a.out, 'cache', tag)
    font_dir = os.path.join(a.out, name)
    os.makedirs(cache, exist_ok=True)

    donor = read_pe_resources(a.donor)
    symbols = font_symbols(donor[('SPEECH_HDR', 256)])
    P = struct.unpack_from('<I', donor[('SPEECH_HDR', 256)], 4)[0]
    if len(symbols) != P or symbols[0] != '$' or any(len(s) != 1 for s in symbols):
        raise SystemExit(f'{a.donor}: phoneme list {symbols} is not a one-character set starting with $')
    lacking = A.compat_symbols() - set(symbols)
    if lacking:
        raise SystemExit(f'{a.donor}: lacks phonemes the alignment tables use: {sorted(lacking)}')

    ids = A.list_corpus(a.corpus)
    phon = phonetics(a.corpus, ids, cache, a.engine, a.donor)
    marks = pitch_marks(a.corpus, ids, cache)
    utts, dropped = load(a.corpus, ids, phon, marks, symbols)
    if not utts:
        raise SystemExit('no usable utterances')
    shift = U.phase_shift(utts)
    for u in utts:
        u.starts = u.starts + shift
    print(f'{len(utts)} utterances aligned, {len(dropped)} dropped; period starts moved {shift} samples')

    st = U.phone_stats(utts)
    L, R = U.select(utts, st)
    dl, dr = donor_tables(donor, symbols)
    L, cov_l = U.fill(L, 0, symbols, dl)
    R, cov_r = U.fill(R, 1, symbols, dr)
    pitch = pitch_field(a.rate, st.f0)
    vowel_levels = [st.level[v] for v in st.level if v in U.VOWELS]
    description = f'{tag} ({os.path.basename(os.path.normpath(a.corpus))}) ' \
                  f'{RATE_NAME[a.rate]} {a.bits}-Bit Font (fbvbuild)'
    res, info = pack(donor, L, R, utts, a.rate, a.bits, pitch, description, float(np.median(vowel_levels)))
    path = write_font(font_dir, name, res, description, a.donor, a.engine)

    held, unused = held_out(utts, L, R, a.corpus)
    chk = render_check(font_dir, name, held + HARVARD, a.bits, st.f0)

    worst = sorted({_key(u): u for T in (L, R) for u in T.values() if u.source == 'direct'}.values(),
                   key=lambda u: -u.score)[:20]
    by_uid = {u.uid: u for u in utts}
    rep = [f'font      {path} ({os.path.getsize(path)} bytes)',
           f'format    {a.rate} Hz {a.bits}-bit; base pitch field {pitch} '
           f'(speaker median F0 {st.f0:.1f} Hz); overall gain {info["gain"]:.2f}',
           f'donor     {a.donor}',
           f'corpus    {a.corpus}: {len(ids)} utterances, {len(utts)} used, {len(dropped)} dropped',
           f'units     {info["lists"]} lists, {info["records"]} records, {info["pcm"]} PCM bytes'
           + (f', {info["empty"]} empty (silence)' if info['empty'] else ''),
           f'coverage  L: {dict(cov_l)}', f'          R: {dict(cov_r)}', '',
           f'check     {chk["rendered"]}/{chk["total"]} sentences rendered '
           f'({N_HELD_OUT} held out, {unused} corpus utterances unused); '
           f'median F0 {chk["f0"]:.1f} Hz vs {st.f0:.1f}; {chk["clipped"]} full-scale samples: '
           + ('PASS' if chk['ok'] else 'FAIL')]
    rep += [f'  error: {e}' for e in chk['errors']]
    rep += ['', 'worst-scoring units (listen to these first):']
    for u in worst:
        s0, s1 = u.recs[0][0], u.recs[-1][1]
        rep.append(f'  {u.pair[0]}->{u.pair[1]}  {u.uid} {s0 / by_uid[u.uid].sr:.3f}-'
                   f'{s1 / by_uid[u.uid].sr:.3f} s  score {u.score:.2f}')
    rep += ['', 'dropped utterances:'] + [f'  {uid}: {why}' for uid, why in dropped]
    rp = os.path.join(font_dir, 'report.txt')
    A.fresh(rp)
    with open(rp, 'w', encoding='utf-8') as f:
        f.write('\n'.join(rep) + '\n')
    print('\n'.join(rep[:9]))
    print(f'report: {rp}')
    return 0 if chk['ok'] else 1


if __name__ == '__main__':
    sys.exit(main())
```

Note that `worst` iterates over `{_key(u): u ...}` so shared units are listed once. A unit cut from a token on the `$` side of a pair still has recs (only `SILENCE` has none, and its source is `'silence'`).

- [ ] **Step 4: Run all tests**

Run: `python -m unittest discover -s tools -p "test_fbvbuild.py" -v`
Expected: all pass.

- [ ] **Step 5: Build BDL at 22050/16**

Run: `python tools/fbvbuild.py C:/Users/abart/Desktop/cmu_us_bdl_arctic`
Expected (first run: a few minutes; it transcribes 1131 lines and computes ZFF marks):
- prints `... utterances aligned, N dropped`, with N ≤ 113 (10%);
- the report's `check` line ends in `PASS`;
- the `coverage` lines: `direct` + `silence` should be the majority of each table's 2209 slots, and `fallback` under 5%;
- `build/voicebuild/BDL_2K6/Voices/BDL_2K6.DLL` exists, with a size in the 3–15 MB range.

If the check fails, read `report.txt`:
- F0 off by more than 5%: compare `st.f0` with `median_f0` of the corpus wavs, and fix `pitch_field` or the vowel-period filter.
- Render errors: run the failing `speak -o` command by hand.
- Full-scale samples: inspect `PEAK_MAX` and the gain.

Fix the cause; do not loosen the check.

- [ ] **Step 6: Compare record conventions with the donor**

Save this as `$TEMP/recprobe.py` (throwaway):

```python
import sys, struct, numpy as np
sys.path.insert(0, 'tools')
from fbvconv import read_pe_resources
for path in sys.argv[1:]:
    r = read_pe_resources(path)
    pcm = np.frombuffer(r[('PCMD', 500)], '<i2').astype(float)
    inst = r[('INST', 400)]
    recs = [struct.unpack_from('<4I', inst, 16 * i) for i in range(len(inst) // 16)]
    v = [x for x in recs if x[0] & 0x80]
    pk = [np.argmax(np.abs(pcm[o // 2:(o + n) // 2])) / (n // 2) for f, n, o, l2 in v if n >= 40]
    print(path, 'records', len(recs), 'voiced', len(v), 'peak at p25/50/75',
          np.round(np.percentile(pk, [25, 50, 75]), 2), 'median len', np.median([x[1] for x in v]))
```

Run: `python "$TEMP/recprobe.py" dist/Voices/ESNA2K6.DLL build/voicebuild/BDL_2K6/Voices/BDL_2K6.DLL`
Expected: BDL's median peak position is between 0.05 and 0.20 (ESNA2K6: 0.10), and its median voiced record length matches 22050/F0 x 2 bytes (about 340–400). A median near 0.5 or 0.9 means the phase calibration is wrong; fix `phase_shift`.

- [ ] **Step 7: Listen**

Run: `build/voicebuild/BDL_2K6/speak.exe BDL_2K6 "The birch canoe slid on the smooth planks."`
Then ask the user to listen to it and to `build/voicebuild/BDL_2K6/wav/check*.wav`. Report the coverage numbers and the worst units from `report.txt`. Tuning `W`, `CLASS_MAX` or `MAX_COST` follows from what they hear. Each change is its own commit with the reason in the message.

- [ ] **Step 8: Build the 11025/8 variant**

Run: `python tools/fbvbuild.py C:/Users/abart/Desktop/cmu_us_bdl_arctic --rate 11025 --bits 8`
Expected: fast (caches hit: no `front-end:` or `pitch marks:` lines), `check ... PASS`, font `build/voicebuild/BDL_1K8/Voices/BDL_1K8.DLL`.

- [ ] **Step 9: Commit**

```bash
git add tools/fbvbuild.py tools/test_fbvbuild.py
git commit -m "fbvbuild: corpus-to-font pipeline with render check and report

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
```

---

### Task 9: Documentation and final verification

**Files:**
- Modify: `README.md` (add a section)
- Modify: `AGENTS.md` ("What has been done" list and the Rules list)

- [ ] **Step 1: Add a README section**

Read `README.md` and add a section after the one on converting voices (match its heading level and tone):

```markdown
## Building a voice from recordings

`tools/fbvbuild.py` makes a new speech font from a phone-aligned corpus in
the CMU ARCTIC layout (`wav/<id>.wav`, `.txt`, `.TextGrid`):

    python tools/fbvbuild.py C:/path/to/cmu_us_bdl_arctic
    python tools/fbvbuild.py C:/path/to/cmu_us_bdl_arctic --rate 11025 --bits 8

The front-end (letter-to-sound rules, dictionaries, prosody) comes from a
donor font (`--donor`, default ESNA2K6). The demi-diphone units are cut from
the recordings: each transcript runs through the donor's own rules
(`speak -t`), is aligned to the TextGrid, and is cut at ZFF pitch marks
(`tools/get_pitchmarks.py`). The result, with a copy of the engine to try it,
goes to `build/voicebuild/<NAME>/`; `report.txt` there lists coverage, check
results and the units to listen to first. Copy `Voices/<NAME>.DLL` and
`.INI` into `dist/Voices` yourself once you like it.
```

- [ ] **Step 2: Update AGENTS.md**

Add to "What has been done" as item 5:

```markdown
5. **Voice builder.** `tools/fbvbuild.py` builds a font from an aligned corpus
   (CMU ARCTIC BDL first): the donor's front-end labels the recordings
   (`speak -t`), units are chosen per demi-diphone slot and cut at ZFF pitch
   marks (`tools/get_pitchmarks.py`, by the user). Tests:
   `python -m unittest discover -s tools -p "test_fbvbuild.py"`.
```

Add to Rules:

```markdown
- The voice builder writes only to `build/voicebuild/` (it refuses `dist/`,
  `test32/` and `build/standalone/`) and removes a file before rewriting it,
  so it never writes through a hard link.
```

- [ ] **Step 3: Final verification**

Run: `sh build.sh`
Expected: `IDENTICAL` for both suites.

Run: `python -m unittest discover -s tools -p "test_fbvbuild.py" -v`
Expected: all pass.

Run: `git status --short`
Expected: only `README.md` and `AGENTS.md` modified, and no stray files (`get_pitchmarks.py` is gone from the root).

- [ ] **Step 4: Commit**

```bash
git add README.md AGENTS.md
git commit -m "Document the voice builder

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
```
