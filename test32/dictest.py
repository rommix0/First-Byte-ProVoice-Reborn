"""Live check of converted dictionaries: load each through the engine's DictAdd
(fbsay FBSAY_DICT=...) and confirm that TextToPhonetics returns every entry's
phonetics for its word.

  python dictest.py DICT.DIC FONT [limit]
"""
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..', 'tools'))
import dicconv

here = os.path.dirname(os.path.abspath(__file__))


def phonetics(font, text, dic):
    env = dict(os.environ, FBSAY_DICT=os.path.abspath(dic))
    out = subprocess.run([os.path.join(here, 'fbsay.exe'), font, text, os.path.join(here, 'out', 'dictest.wav')],
                         capture_output=True, env=env).stdout.decode('latin-1')
    added = re.search(r'DictAdd\(.*\): (-?\d+)', out)
    ph = re.search(r'phonetics: (.*)', out)
    return int(added.group(1)) if added else None, ph.group(1) if ph else ''


def bare(s):
    s = re.sub(r'\\(?:D?\d+[A-Z]|\^)', '', s)       # engine pitch / pause / word-break commands
    s = re.sub(r"\\(['\"-])", r'\1', s)              # the engine escapes bare stress marks
    return re.sub(r'\s+', '', s)


def main():
    dic, font = sys.argv[1:3]
    limit = int(sys.argv[3]) if len(sys.argv) > 3 else None
    _, _, _, entries = dicconv.parse(open(dic, 'rb').read(), dic)
    ok, bad = 0, []
    for word, phon in entries[:limit]:
        w = word.decode('latin-1')
        rc, got = phonetics(font, w.capitalize(), dic)    # ALL-CAPS text is spelled out
        if rc != 0:
            sys.exit(f'DictAdd failed: {rc}')
        if bare(got) == bare(phon.decode('latin-1')):
            ok += 1
        else:
            bad.append((w, phon.decode('latin-1'), got))
    print(f'{dic} on {font}: {ok}/{ok + len(bad)} entries spoken as stored')
    for w, want, got in bad[:15]:
        print(f'  {w!r}: dictionary {want!r} -> engine {got!r}')


if __name__ == '__main__':
    main()
