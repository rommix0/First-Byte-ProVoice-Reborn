"""Render a reference corpus with the real Dr. Sbaitso engine (emulated) and
with the ProVoice SBAITSO font, for prosody comparison."""
import os, subprocess, sys, wave
sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..', 'tools'))
from sbemu import Sbaitso, RATE

here = os.path.dirname(os.path.abspath(__file__))
CORPUS = [
    "Hello, my name is doctor Sbaitso.",
    "I am here to help you. Say whatever is in your mind freely.",
    "Why do you feel that way?",
    "Please tell me more about your problem.",
    "The quick brown fox jumps over the lazy dog.",
    "That is very interesting, but I do not understand.",
    "Are you sure?",
    "Hello, this is a test of the First Byte speech synthesizer.",
]


def main(which='both'):
    out = os.path.join(here, 'out', 'ref')
    os.makedirs(out, exist_ok=True)
    s = Sbaitso() if which in ('both', 'emu') else None
    if s:
        s.set_params(volume=5)          # CTTS.DRV defaults: gender 0, tone 0, volume 5, pitch 5, speed 5
    for i, t in enumerate(CORPUS):
        if s:
            ph = s.translate(t)
            pcm = s.say(t)
            w = wave.open(os.path.join(out, f'emu{i}.wav'), 'wb')
            w.setnchannels(1); w.setsampwidth(1); w.setframerate(RATE); w.writeframes(pcm); w.close()
            open(os.path.join(out, f'emu{i}.txt'), 'w').write(ph + '\n')
            print(f'emu{i}: {len(pcm) / RATE:5.2f}s  {ph}')
        if which in ('both', 'pv'):
            r = subprocess.run([os.path.join(here, 'fbsay.exe'), 'SBAITSO', t,
                                os.path.join(out, f'pv{i}.wav')], capture_output=True, text=True)
            ph = [l for l in r.stdout.splitlines() if l.startswith('phonetics')]
            open(os.path.join(out, f'pv{i}.txt'), 'w').write((ph[0] if ph else '') + '\n')


if __name__ == '__main__':
    main(*(sys.argv[1:] or ['both']))
