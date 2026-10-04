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
