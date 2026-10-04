# Voice builder: ProVoice speech fonts from an aligned speech corpus

Date: 2026-10-03. Status: approved design, awaiting implementation plan.

## Goal

`tools/fbvbuild.py` turns a folder of recorded, phone-aligned speech into a
32-bit ProVoice speech font (`<NAME>.DLL` + `.INI`) that the recompiled
`FBVTV32.DLL` speaks with. It is reusable for any corpus in the CMU ARCTIC
layout. The first corpus and test case is CMU ARCTIC BDL
(`C:\Users\abart\Desktop\cmu_us_bdl_arctic`): 1131 utterances,
`wav/arctic_*.wav` (32 kHz, 16-bit mono), `.txt` transcript and `.TextGrid`
(tiers `words` and `phones`, ARPAbet with stress digits, `""` = silence,
`spn` = noise).

Out of scope: recording or aligning your own voice (a possible later
sub-project), engine changes, the SAPI wrapper.

## How a font is played (what the builder must produce)

From `src/synth.c`, `src/render.c` and the shipped fonts (ESNA2K6 analysed):

- `DEMI` holds two P x P tables of INST list indices (P = phoneme count, 47
  for US English). For phonemes prev -> cur
  the engine plays `L[prev][cur]` then `R[prev][cur]`: L is the second half of
  prev heading into cur, R the first half of cur coming out of prev. Joins
  between consecutive units therefore fall at phone midpoints.
- An INST list is consecutive 16-byte records `{flags, len, offset, len2}`
  into `PCMD`. Flags: `0x2000` first record, `0x100` last, `0x80` voiced,
  `0x04` set on every record of shipped fonts. Voiced records are one pitch
  period each (ESNA2K6: about 200 samples at 22050 Hz); `len2` is a
  pitch-mark offset from the record's end that `wave_adjust` cuts before or
  pads at when retuning the period. Unvoiced records are fixed chunks
  (about 200 samples) that are repeated or dropped for duration.
- `SPEECH_HDR` = 7 u32 (flags, phoneme count, rate, bits, base pitch, 0, 2)
  then the newline-separated phoneme symbols. ESNA2K6: flags 0x12, 22050 Hz,
  16-bit, pitch 205.

The exact `len2` convention (where in the period the mark sits) is measured
from ESNA2K6's voiced records during planning, and the builder copies it.

## Pipeline

```
corpus/  wav/*.wav  *.TextGrid  *.txt
   1 front-end   speak -t: each transcript through the donor's rules and
                 dictionary -> ProVoice phoneme string        (cache phon.json)
   2 align       DP-align engine phonemes to TextGrid phone segments
   3 pitch       ZFF pitch marks per utterance                (cache .npz)
   4 select      one scored corpus token per a->b pair; backoff for gaps
   5 cut         L/R halves -> periods / chunks, resample, level, quantize
   6 pack        resources + donor front-end -> write_pe -> DLL + INI
   7 check       render a sentence set with the real engine; write report
```

### 1. Front-end transcription

A new `-t` option on `test/speak.c` prints `TextToPhonetics(scb, line, 1)`
(dictionary style, no intonation) for each input line. Python is 64-bit and
cannot load the 32-bit engine, so `fbvbuild` runs `speak.exe` in a scratch
folder holding `FBVTV32.DLL` and a `Voices\` folder with only the donor font
and its dictionaries. Commands and stress marks are stripped using the
donor's symbol list. Results are cached in `phon.json`.

Donor default: `dist/Voices/ESNA2K6.DLL` (US English Male #1). `--donor`
selects another font with the same phoneme set.

### 2. Alignment (`tools/fbvalign.py`)

A DP alignment of the engine's phoneme string against the TextGrid phone
segments of the same utterance. The cost uses ARPAbet <-> ProVoice
compatibility classes (for example T ~ {T t X}, AH0 ~ {% ^ !}, ER0 ~ {& R},
IY0 ~ {+ i}). Edit moves:

- 1:1 match (cost by compatibility),
- 1:2 split: one segment carries two engine phonemes (CH -> T S, JH -> d Z).
  The boundary is placed at the frication onset (energy rise above 3 kHz),
  else at 55% of the segment,
- 2:1 merge: two segments form one engine phoneme (AH0 L -> L),
- insertion and deletion (expensive).

TextGrid silences align to `$`; leading and trailing silence frame the
utterance. Any phone next to an insertion or deletion is flagged unusable.
An utterance whose normalised cost exceeds a threshold is dropped and listed
in the report.

Output per utterance: a list of `(symbol, start, end, stressed, usable)`.

### 3. Pitch marks (`tools/get_pitchmarks.py`)

The user's ZFF (zero-frequency filtering) epoch detector moves from the
project root to `tools/`. Its command-line output stays the same. Changes:

1. `zfr()` uses its `aud` argument (it read the global `data`, so it only
   worked as a script).
2. Argument parsing moves under `__main__`, so importing it has no side
   effects.
3. Differencing via `np.diff`, and a centred trend removal that keeps the
   signal length.
4. Defaults r = 0.995, trend window 1.5 x the speaker's median period
   (estimated by a first pass; about 12 ms for BDL).
5. `repair(marks, voiced_spans)`: inside voiced phones, split periods over
   1.6x the local median and merge ones under 0.6x. Voicing comes from the
   aligned labels, not the z-score range.

Measured on 40 BDL utterances (about 3100 vowel periods): 5.7% of periods
jump more than 20% with the old defaults, 3.5% with the new ones. Of the
remaining jumps, 40% are in the phone before a final pause (creak), 34%
missed marks, 16% extra marks. The repair handles the latter, and selection
avoids the rest.

### 4. Unit selection

Candidates for pair (a, b): every usable aligned token of a followed by b
whose halves each hold at least two periods (or 20 ms unvoiced). `spn`
tokens are excluded. Score (lower is better) is a weighted sum of:

- duration of each half versus the phoneme's median,
- F0 at the a|b boundary versus the speaker's median,
- pitch-mark jitter across the token (avoids creak),
- spectral distance (MFCC, 25 ms frame) at both outer cut points to that
  phoneme's centroid, which keeps joins between units smooth,
- a bonus for stressed vowels and a penalty for the phone before a
  phrase-final pause.

Both L[a][b] and R[a][b] come from the same token, so every a|b transition
is real recorded speech.

Backoff for pairs with no candidate, in order:

1. donor sharing: if the donor's `L[a][b]` is the same list as `L[a][b']`
   (likewise R) and the builder has `[a][b']`, reuse that unit;
2. phonetic class: substitute the missing side by the nearest phoneme in
   place and manner (then voicing) that has a token;
3. fallback: a context-free half of the phoneme (its best-scoring half from
   any context).

Identical choices share one INST list, as the shipped fonts do.

### 5. Cutting and signal processing

- Cut points: the midpoints of a and of b, snapped in voiced phones to the
  nearest pitch mark. L = mid(a) -> a|b boundary, R = boundary -> mid(b).
  The boundary itself is snapped to a mark when both sides are voiced.
- Voiced spans: one record per mark-to-mark period, flags `0x84`; `len2`
  per the convention measured from the donor.
- Unvoiced spans: chunks of about 9 ms, flags `0x04`; the last chunk is
  shortened to fit.
- The first record of a list gets `0x2000`, the last `0x100`.
- `$` (silence) lists use a quiet stretch from the corpus's leading
  silences.
- Resampling: 32 kHz -> target rate with `scipy.signal.resample_poly`
  (anti-aliased). Cut positions are computed at the source rate and mapped.
- Level: each unit is scaled so its energy at the outer midpoint equals the
  phoneme's median, with the gain ramped linearly across the unit.
- Quantize: 16-bit signed, or 8-bit unsigned with rounding. No other
  cleanup.

Output formats: `--rate 8000|11025|22050` (default 22050), `--bits 8|16`
(default 16).

### 6. Packing

The builder's own resources are `SPEECH_HDR` (donor fields; rate, bits,
base pitch replaced), `DEMI 258`, `INST 400`, `PCMD 500`, and
`NUMINSTRESOURCES`/`NUMPCMRESOURCES` = 1. Everything else is copied from
the donor: RULE, MOUTH_SHAPES, KERNEL_DIC, the prosody RCDATA, and the
string table. No `DELTA_TABLE`; header flag 0x4 is cleared. `VERSIONNUMBER`
keeps the donor's 6-byte version and gets a new description.

Base pitch: derived from the speaker's median F0. The field's unit (it
looks like a period in samples at the font rate: 22050/205 = 108 Hz) is
confirmed during planning by rendering the donor and measuring F0, and the
result is verified in step 7.

The DLL is written with `fbvconv.write_pe` and re-read with
`read_pe_resources` to check the round trip. The INI is written in the
`mkvoices.py` format (`[SpeechFont]` DefaultDictionary, Description).

### 7. Output, check and report

The output folder is `build/voicebuild/<NAME>/` (`--out` overrides it):

```
<NAME>/FBVTV32.DLL, speak.exe          copied from build/standalone or dist
<NAME>/Voices/<NAME>.DLL, <NAME>.INI   the new font
<NAME>/Voices/<kernel>.DIC, <dict>.DIC the donor's kernel and default dictionaries
<NAME>/wav/*.wav                       check renders
<NAME>/report.txt
```

The builder refuses an output path inside `dist/Voices` or `test32/Voice32`
(AGENTS.md: never write into a voice folder). Copying a finished font into
`dist/` is a manual step.

Check: render a fixed sentence set (10 held-out ARCTIC prompts that the
selection did not use as sources, plus 5 Harvard sentences) with
`speak -o`. Requirements:

- every sentence renders without error,
- no `0xFFFF` slots remain in DEMI,
- the rendered median F0 is within 5% of the target,
- no sample at full scale.

`report.txt` lists: slot coverage by source (direct, donor-shared, class,
fallback), dropped utterances with their alignment cost, the 20
lowest-scoring chosen units (to listen to first), F0 stats, record and PCM
counts, and the font size.

Default name: `BDL_2K6` for 22050/16 and `BDL_1K8` for 11025/8 (the shipped
naming), or `--name`.

## CLI

```
python tools/fbvbuild.py CORPUS [--name NAME] [--rate 22050] [--bits 16]
                         [--donor dist/Voices/ESNA2K6.DLL] [--out DIR]
```

Stages 1 and 3 are cached in the output folder, so rebuilding at another
rate or bit depth reruns only 2 and 4-7.

## Errors

Each failure names the utterance: a missing wav/TextGrid/txt in a set, a
mixed sample rate, a `speak -t` failure, or an unmappable phone label. Bad
alignments drop the utterance (reported) instead of aborting. A donor whose
symbol list differs from the alignment tables is refused.

## Testing

- `tools/test_fbvbuild.py` (plain `unittest`) covers:
  - TextGrid parsing,
  - DP alignment on hand-made cases (CH split, AH0 L merge, insertion,
    deletion),
  - ZFF repair on synthetic pulse trains with a dropped or extra mark,
  - period cutting and INST flags,
  - a DEMI/INST/PCMD round trip through `write_pe`/`read_pe_resources`.
- The end-to-end check in step 7 runs on every build.
- `sh build.sh` must still print IDENTICAL. The only C change is
  `speak -t` (test tool).
- Final judgment: listening to `wav/` and the units the report flags.

## Files

| File | Role |
|---|---|
| `tools/fbvbuild.py` | CLI, selection, cutting, packing, check, report |
| `tools/fbvalign.py` | front-end transcription via `speak -t`, TextGrid parsing, DP alignment |
| `tools/get_pitchmarks.py` | ZFF pitch marks (moved from the root, fixed) |
| `tools/test_fbvbuild.py` | unit tests |
| `test/speak.c` | new `-t` option: print phonetics |

Dependencies: numpy, scipy, soundfile (already installed). No new packages.
