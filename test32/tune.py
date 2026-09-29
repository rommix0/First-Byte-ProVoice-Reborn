"""Fit the SBAITSO font's ProVoice prosody settings (header base pitch + the six
stress pitch/speed increments) to measurements of the real Dr. Sbaitso engine.
Variants are written over Voice32/SBAITSO.DLL; the original is restored."""
import os, shutil, statistics as st, struct, subprocess, sys
sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..', 'tools'))
from fbvconv import read_pe_resources, write_pe
from prosody import summary
from sbref import CORPUS

here = os.path.dirname(os.path.abspath(__file__))
FONT = os.path.join(here, 'Voice32', 'SBAITSO.DLL')
BACKUP = os.path.join(here, 'hyb', 'SBAITSO.base')
OUT = os.path.join(here, 'out', 'tune')
KNOBS = ['PRIMSTRESSPITCHINCR', 'SECSTRESSPITCHINCR', 'DESTRESSPITCHINCR',
         'PRIMSTRESSSPEEDINCR', 'SECSTRESSSPEEDINCR', 'DESTRESSSPEEDINCR']


def metrics(tag):
    R = [summary(os.path.join(here, 'out', 'ref' if tag in ('emu', 'pv', 'fit') else 'tune', f'{tag}{i}.wav'))[0]
         for i in range(len(CORPUS))]
    q = [m for m, t in zip(R, CORPUS) if t.endswith('?')]
    s = [m for m, t in zip(R, CORPUS) if not t.endswith('?')]
    return dict(f0=st.mean(m['f0med'] for m in R),
                range=st.mean(m['f0hi'] / m['f0lo'] for m in R if m['f0lo']),
                fall=st.mean(m['start'] / m['end'] for m in s if m['end']),
                qrise=st.mean(m['end'] / m['start'] for m in q if m['start']),
                active=st.mean(m['active'] for m in R), dur=st.mean(m['dur'] for m in R))


def render(pitch_field, knobs, tag='t'):
    base = read_pe_resources(BACKUP)
    h = bytearray(base[('SPEECH_HDR', 256)])
    struct.pack_into('<I', h, 16, pitch_field)
    base[('SPEECH_HDR', 256)] = bytes(h)
    for k, v in knobs.items():
        base[(10, k)] = struct.pack('<i', v)
    write_pe(base, FONT)
    os.makedirs(OUT, exist_ok=True)
    for i, t in enumerate(CORPUS):
        subprocess.run([os.path.join(here, 'fbsay.exe'), 'SBAITSO', t, os.path.join(OUT, f'{tag}{i}.wav')],
                       capture_output=True)
    return metrics(tag)


def fmt(m):
    return (f"F0 {m['f0']:5.1f}  range {m['range']:4.2f}x  fall {m['fall']:4.2f}x  q-rise {m['qrise']:4.2f}x  "
            f"speaking {m['active']:4.2f}s  total {m['dur']:4.2f}s")


if __name__ == '__main__':
    if not os.path.exists(BACKUP):
        shutil.copyfile(FONT, BACKUP)
    base = read_pe_resources(BACKUP)
    cur = {k: struct.unpack('<i', base[(10, k)][:4])[0] for k in KNOBS}
    print('current knobs:', cur, 'pitch field', struct.unpack_from('<I', base[('SPEECH_HDR', 256)], 16)[0])
    print(f"{'target (real Sbaitso)':34s}", fmt(metrics('emu')))
    try:
        trials = [('base', 100, {})]
        trials += [(f'pitch field {p}', p, {}) for p in (90, 85, 80)]
        trials += [(f'pitch incr x{f}', 100, {k: cur[k] * f for k in KNOBS[:3]}) for f in (2, 4)]
        trials += [(f'speed incr x{f}', 100, {k: cur[k] * f for k in KNOBS[3:]}) for f in (0, 2)]
        for label, p, kn in trials:
            print(f'{label:34s}', fmt(render(p, kn)))
    finally:
        shutil.copyfile(BACKUP, FONT)
