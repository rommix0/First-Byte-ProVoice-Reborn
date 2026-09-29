"""Port a DOS SmoothTalker voice to a 32-bit ProVoice speech font by phoneme
mapping.  The voice's own recordings and instruction lists are kept exactly
(decoded losslessly to 8-bit PCM); the text front-end -- letter-to-sound rules,
prosody values, mouth shapes, strings -- is taken from a ProVoice donor font
with the same US English phoneme set, and each ProVoice phoneme is mapped onto
the nearest SmoothTalker phoneme.

  python dosport.py sbaitso OUT.DLL DONOR.DLL      (Dr. Sbaitso / SBTALKER 3.5)
"""
import struct
import sys
from fbvconv import read_pe_resources, write_pe

# ProVoice US English symbol -> SmoothTalker 3.x phoneme index (SBTALKER table
# at CS 0C60:00AA).  Symbols were identified by running words through ProVoice.
ST3 = {
    '$': 0,                                            # silence
    'i': 39, 'I': 1, '!': 2, 'E': 3, '@': 4, '^': 5, '%': 6, 'a': 7,      # IY IH IX EH AE AH AX AA
    'U': 8, 'u': 40, 'o': 9, 'c': 10, 'R': 43, 'Y': 37, 'e': 38,          # UH UW OW AO ER AY EY
    'O': 41, 'A': 42,                                                     # OY AW
    'l': 29, 'm': 30, 'n': 31, 'N': 32, 'y': 33, 'r': 35, 'w': 36, 'h': 34,
    'b': 18, 'd': 19, 'g': 20, 'v': 25, 'D': 26, 'z': 27, 'Z': 28,        # ... DH z ZH
    'f': 21, 'H': 22, 's': 23, 'S': 24,                                   # f TH s SH
    'P': 11, 'T': 13, 'K': 16,                                            # aspirated p t k
    'p': 12, 't': 14, 'k': 17,                                            # PX TX KX (after s)
    'X': 15,                                                              # DX flap
    # no exact SmoothTalker counterpart -- nearest phoneme:
    '+': 39,   # short unstressed IY (happy, city)   -> IY
    'L': 29,   # syllabic L (bottle)                 -> l
    '&': 43,   # unstressed ER (butter)              -> ER
}
SUBSTITUTED = {'+': 'IY', 'L': 'l', '&': 'ER'}

# ProVoice symbol -> SmoothTalker 2.2 phoneme index (V2DAC/V2FDAC table at
# CS:05F6/05F4; identical in both voices).  2.2 has no IX, flap or unaspirated
# stops: its own parser maps IX->IH, DX->d and PX/TX/KX->p/t/k, so we do too.
ST2 = {
    '$': 0,
    'i': 37, 'I': 1, 'E': 2, '@': 3, '^': 4, '%': 5, 'a': 6, 'U': 7, 'u': 38,     # IY IH EH AE AH AX AA UH UW
    'o': 8, 'c': 9, 'R': 41, 'Y': 35, 'e': 36, 'O': 39, 'A': 40,                 # OW AO ER AY EY OY AW
    'l': 26, 'm': 27, 'n': 28, 'N': 29, 'y': 30, 'r': 32, 'w': 33, 'h': 31,
    'b': 14, 'd': 15, 'g': 17, 'v': 22, 'D': 23, 'z': 24, 'Z': 25,
    'f': 18, 'H': 19, 's': 20, 'S': 21,
    'P': 10, 'T': 11, 'K': 13, 'p': 10, 't': 11, 'k': 13,
    '!': 1,    # IX -> IH   (2.2's own parser does the same)
    'X': 15,   # flap DX -> d (likewise)
    '+': 37,   # short unstressed IY -> IY
    'L': 26,   # syllabic L -> l
    '&': 41,   # unstressed ER -> ER
}
SUBSTITUTED_ST2 = {'!': 'IH', 'X': 'd', '+': 'IY', 'L': 'l', '&': 'ER', 'p t k': 'p t k'}


# Dr. Sbaitso prosody, fitted to the real SBTALKER engine (installed and run
# under emulation by tools/sbemu.py; fit in test32/tune.py) on an 8-sentence
# corpus at CTTS.DRV's default settings (gender 0, tone 0, volume 5, pitch 5,
# speed 5).  ProVoice fonts carry only a base pitch and six stress increments.
# The engine applies stress increments as abrupt pitch steps on syllables,
# while Sbaitso glides between marked levels (1/16 per period); large
# increments widen the measured range but make the contour spike up and down
# (4.8 spikes per 100 voiced frames vs the real 1.2) and weaken the sentence
# fall.  So stress stays gentle (0.1 spikes, strongest fall) and only the base
# pitch moves, to Sbaitso's 88 Hz median.  A livelier 45/30/-30 (base 88) was
# tried and judged worse by ear.  Not reachable from a font: the engine's
# fixed 250/500 ms pauses and its gentle declination (real Sbaitso falls ~1.4x
# across a statement with a 1.74x range).
SBAITSO_PITCH_FIELD = 86
SBAITSO_PROSODY = {'PRIMSTRESSPITCHINCR': 15, 'SECSTRESSPITCHINCR': 10, 'DESTRESSPITCHINCR': -10,
                   'PRIMSTRESSSPEEDINCR': 0, 'SECSTRESSSPEEDINCR': 0, 'DESTRESSSPEEDINCR': 0}


def build(voice, phmap, donor, rate, pitch, description, prosody=None):
    """voice: dict(demi=2*P*P source list keys or None, lists={key: [(wave_addr,
    status, n)]}, waves={addr: [u8 samples]}, P=count)."""
    hdr = donor[('SPEECH_HDR', 256)]
    symbols = [s.decode('latin-1') for s in hdr[28:].rstrip(b'\0').split(b'\n')][:-1] \
        if hdr[28:29] == b'$' else ['$'] + [s.decode('latin-1') for s in hdr[28:].rstrip(b'\0').split(b'\n')][1:-1]
    NP = struct.unpack_from('<I', hdr, 4)[0]
    assert len(symbols) == NP, (len(symbols), NP)
    missing = [s for s in symbols if s not in phmap]
    assert not missing, f'unmapped ProVoice phonemes: {missing}'

    pcm, wave_off = bytearray(), {}
    def place(addr):
        if addr not in wave_off:
            wave_off[addr] = len(pcm)
            pcm.extend(voice['waves'][addr])
        return wave_off[addr]

    inst, list_index = [], {}
    def emit(key):
        if key in list_index:
            return list_index[key]
        list_index[key] = len(inst)
        recs = voice['lists'][key] if key is not None else [(None, 0x04, 1)]
        for k, (addr, status, n) in enumerate(recs):
            if addr is None:                       # "play nothing": one silent sample
                off = len(pcm); pcm.append(128)
            else:
                off = place(addr)
            flags = status | (0x2000 if k == 0 else 0) | (0x100 if k == len(recs) - 1 else 0)
            inst.append(struct.pack('<4I', flags, n, off, 0))
        return list_index[key]

    P = voice['P']
    emit(voice['demi'][0])                         # silence list first, as ProVoice fonts do
    demi = []
    for t in range(2):
        for a in symbols:
            for b in symbols:
                demi.append(emit(voice['demi'][t * P * P + phmap[a] * P + phmap[b]]))

    out = {k: v for k, v in donor.items() if k[0] not in ('SPEECH_HDR', 'DEMI', 'INST', 'PCMD', 'DELTA_TABLE')}
    h = bytearray(hdr)
    struct.pack_into('<3I', h, 8, rate, 8, pitch)
    out[('SPEECH_HDR', 256)] = bytes(h)
    out[('DEMI', 258)] = struct.pack(f'<{len(demi)}I', *demi)
    out[('INST', 400)] = b''.join(inst)
    out[('PCMD', 500)] = bytes(pcm)
    for k, v in (prosody or {}).items():
        out[(10, k)] = struct.pack('<i', v)
    ver = out.get((10, 'VERSIONNUMBER'))
    if ver:
        out[(10, 'VERSIONNUMBER')] = ver[:6] + description.encode('latin-1')
    return out, dict(lists=len(list_index), records=len(inst), pcm=len(pcm),
                     empty=sum(1 for x in voice['demi'] if x is None))


def sbaitso(exe):
    from sbtalker import load, waveforms, P
    v = load(exe)
    waves = waveforms(v)
    lists = {off: [(s * 65536 + o, st, n) for s, o, st, n in recs] for off, recs in v['lists'].items()}
    demi = [None if x == 0xffff else x for x in v['demi']]
    return dict(demi=demi, lists=lists, waves=waves, P=P)


def st22_blend(recs, raw):
    """As-played periods of one list under the 1988 engine's 0x40 blend (code at
    CS:0BCC and CS:0D28): a voiced period after an unvoiced one (or at list
    start) loads a 256-byte buffer, padded with its last sample; each blended
    period then plays  b = ((x + b) >> 1 + b) >> 1  per sample (8-bit add with
    carry into rcr) and stores it back.  Returns one waveform per record."""
    out, buf = [], None
    for w, n, fl in recs:
        x = raw(w, n)
        if not fl & 0x80:
            out.append(x)
            buf = None
            continue
        if buf is None:
            buf = x + [x[-1]] * (256 - len(x))
        if fl & 0x40:
            y = []
            for i, s in enumerate(x):
                b = (((s + buf[i]) >> 1) + buf[i]) >> 1
                buf[i] = b
                y.append(b)
            x = y
        else:
            buf[:len(x)] = x
        out.append(x)
    return out


def smoothtalker22(unpacked_bin, blend=False):
    """SmoothTalker 2.2 voice (EXEPACK-unpacked V2DAC/V2FDAC image, see st22.py).
    ProVoice table 0 [a][b] = transition[a][b]; table 1 [a][b] = phoneme[b]:
    the order the 1988 engine plays them.  blend=True stores each record's
    as-played period under the engine's inter-period blend (st22_blend); the
    default keeps the stored waveforms exactly."""
    from st22 import load
    v = load(unpacked_bin)
    P = 48
    base = v['loc']['waves']
    raw = lambda w, n: list(v['d'][base + w:base + w + n])
    if blend:
        waves, lists = {}, {}
        for off, recs in v['lists'].items():
            played = st22_blend(recs, raw)
            lists[off] = []
            for k, ((w, n, fl), y) in enumerate(zip(recs, played)):
                key = ('b', off, k)
                waves[key] = y
                lists[off].append((key, (fl & 0x80) | 0x04, n))
    else:
        longest = {}
        for recs in v['lists'].values():
            for w, n, fl in recs:
                longest[w] = max(longest.get(w, 0), n)
        waves = {w: raw(w, n) for w, n in longest.items()}
        # flags: 0x80 voiced kept; 0x40 (blend with previous period) has no ProVoice equivalent
        lists = {off: [(w, (fl & 0x80) | 0x04, n) for w, n, fl in recs] for off, recs in v['lists'].items()}
    key = lambda x: None if x == 0xffff else x
    demi = [key(v['trans'][a * P + b]) for a in range(P) for b in range(P)] + \
           [key(v['phon'][b]) for a in range(P) for b in range(P)]
    return dict(demi=demi, lists=lists, waves=waves, P=P)


ST22_RATE = 8523            # 1193182 / 0x8C, the drivers' PIT sample period


if __name__ == '__main__':
    which, dst, donor_path = sys.argv[1:4]
    donor = read_pe_resources(donor_path)
    root = r'C:\Users\abart\Desktop\First Byte ProVoice\other voices'
    subs = SUBSTITUTED
    if which == 'sbaitso':
        voice = sbaitso(root + r'\SBTALKER.EXE')
        res, info = build(voice, ST3, donor, 8000, SBAITSO_PITCH_FIELD,
                          'Dr. Sbaitso (SmoothTalker 3.5, Creative Labs) male voice.', SBAITSO_PROSODY)
    elif which in ('st22male', 'st22female'):
        # pitch fields set so ProVoice's median F0 matches the real driver at
        # its default pitch (emulated: male 109 Hz, female 181 Hz)
        f = 'V2DAC' if which == 'st22male' else 'V2FDAC'
        # blended (as the 1988 engine played it) is the chosen default; --exact
        # keeps the stored waveforms unchanged
        voice = smoothtalker22(rf'{root}\unpacked\{f}.BIN', blend='--exact' not in sys.argv)
        nums = [a for a in sys.argv[4:] if a.isdigit()]
        pitch = int(nums[0]) if nums else (74 if which == 'st22male' else 45)
        res, info = build(voice, ST2, donor, ST22_RATE, pitch,
                          f'SmoothTalker 2.2 {which[4:]} voice (First Byte, 1988).',
                          {'PRIMSTRESSSPEEDINCR': 0, 'SECSTRESSSPEEDINCR': 0, 'DESTRESSSPEEDINCR': 0})
        subs = SUBSTITUTED_ST2
    else:
        sys.exit(f'unknown voice {which}')
    write_pe(res, dst)
    print(f'{which} -> {dst}: {info}')
    print('substitutions (no exact SmoothTalker phoneme):',
          ', '.join(f'{k}->{v}' for k, v in subs.items()))
