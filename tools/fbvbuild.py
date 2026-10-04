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
