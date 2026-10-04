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


def _check_record_count(n):
    """The engine treats INST record index 0xFFFF as "no record": it ends a
    list early (synth.c) and a list starting there plays nothing (phon.c), so
    a font holds at most 0xFFFF records (indices 0..0xFFFE)."""
    if n > 0xFFFF:
        raise RuntimeError(f'{n} INST records: a font may hold at most 65535 '
                           '(the engine reads record index 0xFFFF as "no record")')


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
    _check_record_count(len(inst))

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


def _corpus_id(corpus):
    # the cache folder is named by speaker_tag, which two corpora can share
    # (and ARCTIC uids repeat across speakers), so each cache records its corpus
    return os.path.normcase(os.path.abspath(corpus))


def phonetics(corpus, ids, cache, engine, donor):
    """Cached mode-1 phonetics of every transcript ({uid: string}).  The cache
    belongs to one corpus and donor (else it is discarded) and keeps each
    line's text, so an edited transcript is transcribed again."""
    path = os.path.join(cache, 'phon.json')
    tag = os.path.basename(donor).upper()
    texts = {i: A.read_text(corpus, i) for i in ids}
    have = {}
    if os.path.isfile(path):
        with open(path, encoding='utf-8') as f:
            old = json.load(f)
        if old.get('_donor') == tag and old.get('_corpus') == _corpus_id(corpus):
            have = old.get('lines', {})
    todo = [i for i in ids if i not in have or have[i][0] != texts[i]]
    if todo:
        fe = os.path.join(cache, 'frontend')
        A.stage_engine(engine, fe)
        A.copy_font(donor, os.path.join(fe, 'Voices'))
        voice = os.path.splitext(tag)[0]
        print(f'front-end: {len(todo)} transcripts through {voice}')
        lines = A.transcribe(os.path.join(fe, 'speak.exe'), voice, [texts[i] for i in todo])
        have.update({i: [texts[i], ln] for i, ln in zip(todo, lines)})
        A.fresh(path)
        with open(path, 'w', encoding='utf-8') as f:
            json.dump(dict(_donor=tag, _corpus=_corpus_id(corpus), lines=have), f, indent=0)
    return {i: have[i][1] for i in ids}


def pitch_marks(corpus, ids, cache):
    """Cached raw ZFF marks of every utterance ({uid: int64 array}).  The cache
    belongs to one corpus (else it is discarded); a uid's marks are reused
    only while its wav keeps the size and mtime they were computed from."""
    path = os.path.join(cache, 'marks.npz')
    have, stamps = {}, {}
    if os.path.isfile(path):
        with np.load(path) as z:                 # closed again before the file is rewritten
            meta = json.loads(str(z['_meta'])) if '_meta' in z.files else {}
            if meta.get('corpus') == _corpus_id(corpus):
                stamps = meta['stamps']
                have = {k: z[k] for k in z.files if k != '_meta'}
    now = {}
    for uid in ids:
        s = os.stat(A.wav_path(corpus, uid))
        now[uid] = [s.st_size, s.st_mtime_ns]
    todo = [i for i in ids if i not in have or stamps.get(i) != now[i]]
    for n, uid in enumerate(todo):
        if n % 100 == 0:
            print(f'pitch marks: {n}/{len(todo)}')
        x, sr = sf.read(A.wav_path(corpus, uid), dtype='int16')
        have[uid] = get_pitchmarks(as_float(x), sr)
        stamps[uid] = now[uid]
    if todo:
        A.fresh(path)
        meta = json.dumps(dict(corpus=_corpus_id(corpus), stamps=stamps))
        np.savez(path, _meta=np.array(meta), **have)
    return {i: have[i] for i in ids}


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
        try:
            toks = A.parse_phonetics(phon[uid], symbols)
        except ValueError as e:
            # the donor's dictionary can write a symbol its font lacks
            # (ESNA2K6: 'chauffeur' -> SoF'R); such a line cannot be aligned
            dropped.append((uid, f'front-end output: {str(e).split(" in ")[0]}'))
            continue
        segs, cost = A.align(phones, toks)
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


def full_scale(y, bits):
    """Count the samples of an int16 render at the format's extremes.  The
    engine widens 8-bit 1 and 255 (the builder's -127 and +127) to -32512 and
    +32512; 16-bit extremes are +-32767."""
    top = 32767 if bits == 16 else 32512
    return int(np.sum((y <= -top) | (y >= top)))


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
        clipped += full_scale(y, bits)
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


def check_donor_header(hdr):
    """Refuse a donor whose SPEECH_HDR flags have 0x8 set: the engine would
    then read the INST len2 field as a base length (render.c), while the
    builder writes it as a pitch-mark offset."""
    flags = struct.unpack_from('<I', hdr, 0)[0]
    if flags & 0x8:
        raise SystemExit(f'donor SPEECH_HDR flags {flags:#x} have 0x8 set: its records use len2 as a '
                         'base length, which the builder does not write; choose another --donor')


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
    check_donor_header(donor[('SPEECH_HDR', 256)])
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
