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


def copy_file(src, dst):
    """Copy src over dst (removed first, see fresh).  When both are the same
    file the copy is skipped: removing dst would delete the source."""
    if os.path.exists(dst) and os.path.samefile(src, dst):
        return
    fresh(dst)
    shutil.copyfile(src, dst)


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
        copy_file(src, os.path.join(dest, f))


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
        copy_file(p, os.path.join(voices, f))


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
        if move == 'del':       # no phone to read: pi can be n
            bad.update((len(segs) - 1, len(segs)))
            continue
        t0, t1, _ = phones[pi]
        if move == 'sil':
            segs.append(Seg('$', t0, t1))
        elif move == 'skip':
            segs.append(Seg('?', t0, t1, usable=False))
            bad.update((len(segs) - 2, len(segs)))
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
        # a TextGrid phone may run past the end of the wav; a frame shorter
        # than the FFT mask would not fit `freq >= 3000`
        a, b = int(round(s.t0 * sr)), min(int(round(nxt.t1 * sr)), len(x))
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
