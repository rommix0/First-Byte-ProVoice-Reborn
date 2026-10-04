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
