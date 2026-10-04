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


TEXTGRID = '''File type = "ooTextFile"
Object class = "TextGrid"

xmin = 0
xmax = 0.5
tiers? <exists>
size = 2
item []:
    item [1]:
        class = "IntervalTier"
        name = "words"
        xmin = 0
        xmax = 0.5
        intervals: size = 1
        intervals [1]:
            xmin = 0.0
            xmax = 0.5
            text = "hi"
    item [2]:
        class = "IntervalTier"
        name = "phones"
        xmin = 0
        xmax = 0.5
        intervals: size = 3
        intervals [1]:
            xmin = 0.0
            xmax = 0.1
            text = ""
        intervals [2]:
            xmin = 0.1
            xmax = 0.25
            text = "HH"
        intervals [3]:
            xmin = 0.25
            xmax = 0.5
            text = "AY1"
'''
ENGINE = os.path.join(PROJECT, 'dist')
DONOR = os.path.join(ENGINE, 'Voices', 'ESNA2K6.DLL')


class Corpus(unittest.TestCase):
    def test_read_textgrid_phones(self):
        import fbvalign as A
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, 'x.TextGrid')
            with open(p, 'w') as f:
                f.write(TEXTGRID)
            self.assertEqual(A.read_textgrid(p), [(0.0, 0.1, ''), (0.1, 0.25, 'HH'), (0.25, 0.5, 'AY1')])
            self.assertEqual(A.read_textgrid(p, 'words'), [(0.0, 0.5, 'hi')])

    def test_list_corpus(self):
        import fbvalign as A
        with tempfile.TemporaryDirectory() as d:
            os.mkdir(os.path.join(d, 'wav'))
            for stem, exts in (('b', ('.wav', '.txt', '.TextGrid')), ('a', ('.wav', '.txt', '.TextGrid'))):
                for e in exts:
                    open(os.path.join(d, 'wav', stem + e), 'w').close()
            self.assertEqual(A.list_corpus(d), ['a', 'b'])
            os.remove(os.path.join(d, 'wav', 'b.txt'))
            with self.assertRaisesRegex(ValueError, r'^b: missing \.txt'):
                A.list_corpus(d)

    def test_parse_phonetics_mode1(self):
        import fbvalign as A
        toks = A.parse_phonetics(r"\'cH&%vD%d\'endZ&Tr\'eL", US)
        self.assertEqual(''.join(s for s, _ in toks), 'cH&%vD%dendZ&TreL')
        self.assertEqual([s for s, st in toks if st], ['c', 'e', 'e'])

    def test_parse_phonetics_skips_commands(self):
        import fbvalign as A
        toks = A.parse_phonetics(r"\116H  \^  \'cH& \^  \105H  %v \D250M ", US)
        self.assertEqual(toks, [('c', True), ('H', False), ('&', False), ('%', False), ('v', False)])

    def test_parse_phonetics_rejects_unknown(self):
        import fbvalign as A
        with self.assertRaises(ValueError):
            A.parse_phonetics('aJb', US)

    @unittest.skipUnless(os.path.isfile(DONOR), 'needs dist/ (sh build.sh)')
    def test_transcribe_with_staged_engine(self):
        import fbvalign as A
        with tempfile.TemporaryDirectory() as d:
            A.stage_engine(ENGINE, d)
            A.copy_font(DONOR, os.path.join(d, 'Voices'))
            self.assertTrue(os.path.isfile(os.path.join(d, 'Voices', 'ENNBKERN.DIC')))
            out = A.transcribe(os.path.join(d, 'speak.exe'), 'ESNA2K6',
                               ['Author of the danger trail.', 'Church judge.'])
        self.assertEqual(out, [r"\'cH&%vD%d\'endZ&Tr\'eL", r"TS\'RTSdZ\'^dZ"])

    def test_stage_engine_in_place(self):
        # the engine folder staged onto itself must not delete its own files
        import fbvalign as A
        with tempfile.TemporaryDirectory() as d:
            for f in ('FBVTV32.DLL', 'speak.exe'):
                with open(os.path.join(d, f), 'wb') as g:
                    g.write(b'x' + f.encode())
            A.stage_engine(d, d)
            for f in ('FBVTV32.DLL', 'speak.exe'):
                with open(os.path.join(d, f), 'rb') as g:
                    self.assertEqual(g.read(), b'x' + f.encode())

    @unittest.skipUnless(os.path.isfile(DONOR), 'needs dist/ (sh build.sh)')
    def test_copy_font_in_place(self):
        # copying a font's files into its own folder must leave them intact
        import shutil
        import fbvalign as A
        with tempfile.TemporaryDirectory() as d:
            names = ['ESNA2K6.DLL', 'ESNA2K6.INI'] + [n for n in A.font_dictionaries(DONOR) if n]
            for n in names:
                shutil.copyfile(os.path.join(os.path.dirname(DONOR), n), os.path.join(d, n))
            sizes = {n: os.path.getsize(os.path.join(d, n)) for n in names}
            A.copy_font(os.path.join(d, 'ESNA2K6.DLL'), d)
            self.assertEqual({n: os.path.getsize(os.path.join(d, n)) for n in names}, sizes)

    @unittest.skipUnless(os.path.isfile(DONOR), 'needs dist/ (sh build.sh)')
    def test_font_dictionaries(self):
        import fbvalign as A
        self.assertEqual(A.font_dictionaries(DONOR), ('ENNBKERN.DIC', 'FBVN_EN.DIC'))


def P(*labels, step=0.1):
    """TextGrid phones at `step` second intervals."""
    return [(i * step, (i + 1) * step, l) for i, l in enumerate(labels)]


def T(s, stressed=''):
    return [(c, c in stressed) for c in s]


class Align(unittest.TestCase):
    def test_exact(self):
        import fbvalign as A
        segs, cost = A.align(P('', 'HH', 'AY1', ''), T('hY', 'Y'))
        self.assertEqual([s.sym for s in segs], ['$', 'h', 'Y', '$'])
        self.assertEqual(cost, 0)
        self.assertTrue(all(s.usable for s in segs))
        self.assertTrue(segs[2].stressed)
        self.assertAlmostEqual(segs[2].t0, 0.2)

    def test_affricate_split(self):
        import fbvalign as A
        segs, cost = A.align(P('CH', 'ER1', 'CH'), T('TSRTS'))
        self.assertEqual(cost, 0)
        self.assertEqual([s.sym for s in segs], list('TSRTS'))
        self.assertTrue(segs[0].split and not segs[1].split)
        self.assertAlmostEqual(segs[0].t1, 0.055)
        self.assertAlmostEqual(segs[1].t0, 0.055)

    def test_merge(self):
        import fbvalign as A
        segs, cost = A.align(P('B', 'AA1', 'T', 'AH0', 'L'), T('baXL'))
        self.assertEqual(cost, 0)
        self.assertEqual([s.sym for s in segs], list('baXL'))
        self.assertAlmostEqual(segs[3].t0, 0.3)
        self.assertAlmostEqual(segs[3].t1, 0.5)

    def test_engine_phoneme_without_segment(self):
        import fbvalign as A
        segs, cost = A.align(P('S', 'T', 'AA1', 'P'), T('staPs'))
        self.assertAlmostEqual(cost, 3 / 5)
        self.assertEqual([s.sym for s in segs], list('staP'))
        self.assertFalse(segs[3].usable)            # next to the gap
        self.assertTrue(segs[2].usable)

    def test_segment_without_phoneme(self):
        import fbvalign as A
        segs, cost = A.align(P('S', 'T', 'AA1', 'P'), T('saP'))
        self.assertEqual([s.sym for s in segs], list('s?aP'))
        self.assertEqual([s.usable for s in segs], [False, False, False, True])

    def test_near_substitution_is_unusable(self):
        import fbvalign as A
        segs, cost = A.align(P('IY1'), T('E'))
        self.assertEqual(cost, 1)
        self.assertFalse(segs[0].usable)

    def test_known_labels_and_symbols(self):
        import fbvalign as A
        for lab in ('', 'spn', 'AH0', 'AY1', 'CH', 'JH', 'NG', 'ZH'):
            self.assertTrue(A.known_label(lab), lab)
        self.assertFalse(A.known_label('XX1'))
        self.assertLessEqual(A.compat_symbols(), set(US))

    def test_refine_split_finds_frication(self):
        import fbvalign as A
        sr = 16000
        rng = np.random.default_rng(0)
        x = np.concatenate([rng.normal(0, 0.001, int(0.06 * sr)), rng.normal(0, 0.3, int(0.04 * sr))])
        segs = [A.Seg('T', 0.0, 0.055, split=True), A.Seg('S', 0.055, 0.1)]
        A.refine_splits(segs, x, sr)
        self.assertAlmostEqual(segs[0].t1, 0.06, delta=0.0051)
        self.assertEqual(segs[0].t1, segs[1].t0)

    def test_refine_split_clamps_to_the_wav(self):
        # the TextGrid's last phone may run past the end of the wav
        import fbvalign as A
        sr = 16000
        rng = np.random.default_rng(0)
        x = np.concatenate([rng.normal(0, 0.001, int(0.06 * sr)), rng.normal(0, 0.3, int(0.0403 * sr))])
        segs = [A.Seg('T', 0.0, 0.055, split=True), A.Seg('S', 0.055, 0.12)]     # wav ends at 0.1003 s
        A.refine_splits(segs, x, sr)
        self.assertAlmostEqual(segs[0].t1, 0.06, delta=0.0051)


def synthetic_utt():
    """$ (0-0.1 s), voiced 'a' at 125 Hz (0.1-0.3), noise 's' (0.3-0.45), $ (to 0.55)."""
    import fbvalign as A
    import fbvunits as U
    sr = 16000
    rng = np.random.default_rng(1)
    v, pulses = voiced_signal(sr, 125, 0.2)
    x = np.concatenate([np.zeros(1600), v, rng.normal(0, 0.06, 2400), np.zeros(1600)])
    x16 = np.round(x * 32767).astype(np.int16)
    segs = [A.Seg('$', 0.0, 0.1), A.Seg('a', 0.1, 0.3, True), A.Seg('s', 0.3, 0.45), A.Seg('$', 0.45, 0.55)]
    starts = (pulses + 1600).astype(np.int64)            # 1600, 1728, ... 4672
    return U.Utt('u1', x16, sr, segs, starts)


class Geometry(unittest.TestCase):
    def test_phone_distance(self):
        import fbvunits as U
        self.assertEqual(U.phone_distance('t', 't'), 0)
        self.assertEqual(U.phone_distance('T', 't'), 0.5)
        self.assertLess(U.phone_distance('d', 't'), U.phone_distance('d', 'S'))
        self.assertLess(U.phone_distance('i', 'I'), U.phone_distance('i', 'a'))
        self.assertGreaterEqual(U.phone_distance('a', 's'), 10)
        self.assertEqual(U.phone_distance('a', '$'), 20)

    def test_span_records_voiced(self):
        import fbvunits as U
        starts = np.array([100, 200, 300, 400], np.int64)
        r = U.span_records(starts, 100, 450, True, 16000)
        self.assertEqual(r, [(100, 200, True), (200, 300, True), (300, 400, True), (400, 450, False)])

    def test_span_records_unvoiced_chunks(self):
        import fbvunits as U
        r = U.span_records(np.array([], np.int64), 0, 500, False, 16000)   # chunk = 144
        self.assertEqual(r, [(0, 144, False), (144, 288, False), (288, 432, False), (432, 500, False)])
        r = U.span_records(np.array([], np.int64), 0, 330, False, 16000)   # rest 42 < 48: merged
        self.assertEqual(r, [(0, 144, False), (144, 330, False)])
        self.assertEqual(U.span_records(np.array([], np.int64), 5, 5, False, 16000), [])

    def test_span_records_rejects_implausible_periods(self):
        import fbvunits as U
        starts = np.array([0, 10, 1000], np.int64)         # 10 samples: 1600 Hz
        r = U.span_records(starts, 0, 1000, True, 16000)
        self.assertFalse(any(v for _, _, v in r))

    def test_cut_points(self):
        import fbvunits as U
        u = synthetic_utt()
        self.assertEqual(U.cut_points(u, 0), (1600, 1600, 3136))   # $ -> a: mid a snapped
        self.assertEqual(U.cut_points(u, 1), (3136, 4800, 6000))   # a -> s: boundary raw
        self.assertEqual(U.cut_points(u, 2), (6000, 7200, 7200))   # s -> $

    def test_phase_shift(self):
        import fbvunits as U
        u = synthetic_utt()
        u.starts = u.starts - 30                 # marks well before the pulses
        u.starts = u.starts + U.phase_shift([u])
        fr = [np.argmax(np.abs(u.x[a:b].astype(float))) / (b - a)
              for a, b in zip(u.starts[1:-2], u.starts[2:-1])]
        self.assertAlmostEqual(float(np.median(fr)), U.PEAK_AT, delta=0.03)


class Selection(unittest.TestCase):
    def test_stats_and_features(self):
        import fbvunits as U
        u = synthetic_utt()
        st = U.phone_stats([u])
        self.assertEqual(set(st.half), {'a', 's'})
        self.assertAlmostEqual(st.half['a'], 0.1)
        self.assertAlmostEqual(st.f0, 125, delta=1)
        self.assertEqual(set(u.feat), {1, 2})
        self.assertEqual(u.feat[1][0].shape, (12,))

    def test_select_synthetic(self):
        import fbvunits as U
        u = synthetic_utt()
        st = U.phone_stats([u])
        L, R = U.select([u], st)
        self.assertEqual(set(L), {('$', 'a'), ('a', 's'), ('s', '$')})
        self.assertIs(L[('$', 'a')], U.SILENCE)
        self.assertIs(R[('s', '$')], U.SILENCE)
        recs = L[('a', 's')].recs
        self.assertTrue(all(v for _, _, v in recs[:-1]))
        self.assertEqual(recs[-1], (4672, 4800, False))     # last pulse 4672; 4800 is no start
        self.assertEqual(recs[0][0], 3136)
        self.assertTrue(all(r[1] == n[0] for r, n in zip(recs, recs[1:])))   # contiguous
        self.assertTrue(all(not v for _, _, v in R[('a', 's')].recs))
        self.assertEqual(R[('a', 's')].recs[0][0], 4800)
        self.assertEqual(R[('$', 'a')].recs[0], (1600, 1728, True))
        s0, g0, s1, g1 = L[('a', 's')].gain
        self.assertEqual((s0, s1), (3136, 6000))
        self.assertAlmostEqual(g0, 1.0)

    def test_fill(self):
        import fbvunits as U
        syms = ['$', 'a', 's', 't']
        u1 = U.Unit('x', [(0, 10, False)], (0, 1.0, 10, 1.0), 1.0, ('a', 's'))
        u2 = U.Unit('x', [(10, 20, False)], (10, 1.0, 20, 1.0), 2.0, ('a', '$'))
        table = {('a', 's'): u1, ('a', '$'): u2, ('$', 'a'): U.SILENCE}
        donor = {(a, b): 10 * i + j for i, a in enumerate(syms) for j, b in enumerate(syms)}
        donor[('a', 't')] = donor[('a', 's')]          # the donor shares these two lists
        out, n = U.fill(table, 0, syms, donor)
        self.assertEqual(len(out), 16)
        self.assertEqual(out[('a', 't')].source, 'donor')
        self.assertEqual(out[('a', 't')].recs, u1.recs)
        self.assertEqual(out[('a', 'a')].source, 'fallback')    # nearest context too far
        self.assertEqual(out[('a', 'a')].recs, u1.recs)         # best-scoring a half
        self.assertIs(out[('s', 'a')], U.SILENCE)               # no s units at all
        self.assertIs(out[('$', 's')], U.SILENCE)
        self.assertEqual(n['direct'], 2)

    def test_fill_does_not_group_play_nothing_slots(self):
        # donor list 0xFFFF means "play nothing", not one shared list
        import fbvunits as U
        syms = ['$', 'a', 's', 't']
        u1 = U.Unit('x', [(0, 10, False)], (0, 1.0, 10, 1.0), 1.0, ('a', 's'))
        donor = {(a, b): 10 * i + j for i, a in enumerate(syms) for j, b in enumerate(syms)}
        donor[('a', 's')] = donor[('a', 't')] = 0xFFFF
        out, _ = U.fill({('a', 's'): u1}, 0, syms, donor)
        self.assertNotEqual(out[('a', 't')].source, 'donor')

    def test_fill_by_class(self):
        import fbvunits as U
        syms = ['$', 'a', 'd', 't']
        u1 = U.Unit('x', [(0, 10, False)], (0, 1.0, 10, 1.0), 1.0, ('a', 'd'))
        out, _ = U.fill({('a', 'd'): u1}, 0, syms, {})
        self.assertEqual(out[('a', 't')].source, 'class')        # d stands in for t

    def test_select_prefers_the_better_token(self):
        import dataclasses
        import fbvunits as U
        good = synthetic_utt()
        bad = dataclasses.replace(synthetic_utt(), uid='u2')
        # Same audio, but every other period start moved 20 samples (about 16%
        # of a 128-sample period): irregular periods, which W['jit'] penalises.
        bad.starts = bad.starts + np.where(np.arange(len(bad.starts)) % 2, 20, 0)
        st = U.phone_stats([good, bad])
        sc = {}
        for u in (good, bad):
            cuts = U.cut_points(u, 1)
            self.assertGreaterEqual(cuts[1] - cuts[0], 0.005 * u.sr)    # both halves pass the 5 ms minimum
            self.assertGreaterEqual(cuts[2] - cuts[1], 0.005 * u.sr)
            sc[u.uid] = U.score(u, 1, cuts, st)
        self.assertLess(sc['u1'], sc['u2'])
        for order in ([bad, good], [good, bad]):         # the order must not matter
            L, R = U.select(order, st)
            self.assertEqual(L[('a', 's')].uid, 'u1')
            self.assertAlmostEqual(L[('a', 's')].score, sc['u1'])

    def test_fill_right_side(self):
        import fbvunits as U
        syms = ['$', 'a', 's', 't']
        # R table: the unit is the half of b, the other side is a.
        u1 = U.Unit('x', [(0, 10, False)], (0, 1.0, 10, 1.0), 1.0, ('a', 's'))
        u2 = U.Unit('x', [(10, 20, False)], (10, 1.0, 20, 1.0), 2.0, ('$', 's'))
        table = {('a', 's'): u1, ('$', 's'): u2, ('a', '$'): U.SILENCE}
        donor = {(a, b): 10 * i + j for i, a in enumerate(syms) for j, b in enumerate(syms)}
        donor[('t', 's')] = donor[('a', 's')]          # same list, same own phoneme s
        out, n = U.fill(table, 1, syms, donor)
        self.assertEqual(len(out), 16)
        self.assertEqual(out[('t', 's')].source, 'donor')
        self.assertEqual(out[('t', 's')].recs, u1.recs)
        self.assertEqual(out[('s', 's')].source, 'fallback')    # a and $ are both too far from s
        self.assertEqual(out[('s', 's')].recs, u1.recs)         # best-scoring s half
        self.assertIs(out[('a', '$')], U.SILENCE)               # own phoneme $ on side 1
        self.assertEqual(out[('a', 't')].source, 'fallback')    # no t units: s is within CLASS_MAX of t (3.0)
        self.assertEqual(out[('a', 't')].recs, u1.recs)
        self.assertEqual(n['direct'], 2)

    def test_fill_by_class_right_side(self):
        import fbvunits as U
        syms = ['$', 'a', 'd', 't']
        u1 = U.Unit('x', [(0, 10, False)], (0, 1.0, 10, 1.0), 1.0, ('d', 'a'))
        out, _ = U.fill({('d', 'a'): u1}, 1, syms, {})
        self.assertEqual(out[('t', 'a')].source, 'class')        # d stands in for t as the left context
        self.assertEqual(out[('t', 'a')].recs, u1.recs)

    def test_fill_phoneme_without_units(self):
        import fbvunits as U
        syms = ['$', 'a', 'd', 't']
        u1 = U.Unit('x', [(0, 10, False)], (0, 1.0, 10, 1.0), 1.0, ('d', 'a'))
        out, _ = U.fill({('d', 'a'): u1}, 0, syms, {})
        self.assertEqual(out[('t', 'a')].source, 'fallback')     # no t units: d's best unit
        self.assertEqual(out[('t', 'a')].recs, u1.recs)
        self.assertIs(out[('a', 'a')], U.SILENCE)                # a has none, d is too far from a


def fake_donor():
    hdr = struct.pack('<7I', 0x16, 3, 11025, 8, 50, 0, 2) + b'$\na\ns\n\0'
    return {('SPEECH_HDR', 256): hdr, ('DEMI', 258): struct.pack('<18I', *range(18)),
            ('INST', 400): b'\0' * 16, ('PCMD', 500): b'\0', ('DELTA_TABLE', 1): b'xx',
            ('RULE', 300): b'rules', (10, 'VERSIONNUMBER'): b'\x02\x00\x01\x00\x00\x00Old voice.',
            (10, 'NUMINSTRESOURCES'): b'\x01\x00', (10, 'NUMPCMRESOURCES'): b'\x01\x00'}


def inst_lists(res):
    inst = res[('INST', 400)]
    recs = [struct.unpack_from('<4I', inst, 16 * i) for i in range(len(inst) // 16)]
    demi = struct.unpack(f'<{len(res[("DEMI", 258)]) // 4}I', res[('DEMI', 258)])
    lists = {}
    for i in set(demi):
        out, j = [], i
        while True:
            out.append(recs[j])
            j += 1
            if recs[j - 1][0] & 0x100:
                break
        lists[i] = out
    return demi, lists


class Packing(unittest.TestCase):
    def setUp(self):
        import fbvunits as U
        sr = 16000
        t = np.arange(int(0.5 * sr)) / sr
        x = np.round(0.25 * np.sin(2 * np.pi * 200 * t) * 32767).astype(np.int16)
        self.utt = U.Utt('u1', x, sr, [], np.array([], np.int64))
        uv = U.Unit('u1', [(1600, 1760, True), (1760, 1920, True)], (1600, 1.0, 1920, 1.0), 0.0, ('a', 's'))
        uu = U.Unit('u1', [(4800, 4944, False)], (4800, 1.0, 4944, 1.0), 0.0, ('a', 's'))
        syms = ['$', 'a', 's']
        self.L = {(a, b): U.SILENCE for a in syms for b in syms}
        self.R = dict(self.L)
        self.L[('a', 's')] = uv
        self.L[('a', 'a')] = U.Unit(**{**uv.__dict__, 'source': 'donor'})   # same audio, other source
        self.R[('a', 's')] = uu

    def pack(self, bits=16):
        import fbvbuild as B
        return B.pack(fake_donor(), self.L, self.R, [self.utt], 22050, bits, 200, 'Test voice.', 0.1)

    def test_header_and_copied_resources(self):
        res, info = self.pack()
        h = res[('SPEECH_HDR', 256)]
        self.assertEqual(struct.unpack_from('<7I', h), (0x12, 3, 22050, 16, 200, 0, 2))
        self.assertEqual(h[28:], b'$\na\ns\n\0')
        self.assertNotIn(('DELTA_TABLE', 1), res)
        self.assertEqual(res[('RULE', 300)], b'rules')
        self.assertEqual(res[(10, 'VERSIONNUMBER')], b'\x02\x00\x01\x00\x00\x00Test voice.')
        self.assertAlmostEqual(info['gain'], 1.1)

    def test_lists(self):
        res, info = self.pack()
        demi, lists = inst_lists(res)
        self.assertEqual(len(demi), 18)
        self.assertEqual(demi[0], 0)                         # L[$][$]: silence, first
        sil = lists[0]
        self.assertEqual(len(sil), 10)
        self.assertTrue(all(r[1] == 440 for r in sil))       # 220 samples x 2 bytes
        self.assertEqual(demi[1 * 3 + 2], demi[1 * 3 + 1])   # L[a][s] and L[a][a] share a list
        for recs in lists.values():
            self.assertTrue(recs[0][0] & 0x2000)
            self.assertTrue(all(not (r[0] & 0x2000) for r in recs[1:]))
            self.assertTrue(all(r[0] & 0x04 for r in recs))
        voiced = lists[demi[1 * 3 + 2]]
        self.assertEqual([r[0] for r in voiced], [0x2084, 0x184])
        for f, ln, off, l2 in voiced:
            self.assertEqual(ln % 2, 0)
            self.assertEqual(l2 % 2, 0)
            self.assertAlmostEqual(l2 / ln, 0.29, delta=0.02)
            self.assertAlmostEqual(ln / 2, 220.5, delta=1)
        unv = lists[demi[9 + 1 * 3 + 2]]                     # R[a][s]
        self.assertEqual([r[0] for r in unv], [0x2104])
        self.assertEqual(unv[0][3], 0)
        pcm = np.frombuffer(res[('PCMD', 500)], '<i2')
        self.assertLess(int(np.abs(pcm.astype(int)).max()), 32767)
        self.assertEqual(info['lists'], 3)

    def test_eight_bit(self):
        res, _ = self.pack(bits=8)
        demi, lists = inst_lists(res)
        self.assertTrue(all(r[1] == 220 for r in lists[0]))
        pcm = np.frombuffer(res[('PCMD', 500)], np.uint8)
        self.assertEqual(int(pcm[0]), 128)
        self.assertTrue(0 < pcm.min() and pcm.max() < 255)

    def test_pe_round_trip(self):
        from fbvconv import write_pe, read_pe_resources
        res, _ = self.pack()
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, 'T.DLL')
            write_pe(res, p)
            self.assertEqual(read_pe_resources(p), res)

    def test_record_count_limit(self):
        # index 0xFFFF ends a list early in the engine and a list starting there plays nothing
        import fbvbuild as B
        B._check_record_count(0xFFFF)               # records 0..0xFFFE
        with self.assertRaises(RuntimeError):
            B._check_record_count(0x10000)

    def test_full_scale_count(self):
        import fbvbuild as B
        y16 = np.array([-32767, -32766, 0, 32766, 32767], np.int16)
        self.assertEqual(B.full_scale(y16, 16), 2)
        y8 = np.array([-32512, -32511, 0, 32511, 32512, 32767], np.int16)   # 8-bit 1 and 255 after widening
        self.assertEqual(B.full_scale(y8, 8), 3)

    def test_donor_flags_refused(self):
        import fbvbuild as B
        B.check_donor_header(fake_donor()[('SPEECH_HDR', 256)])       # flags 0x16
        hdr = struct.pack('<I', 0x1e) + fake_donor()[('SPEECH_HDR', 256)][4:]
        with self.assertRaises(SystemExit):
            B.check_donor_header(hdr)

    def test_pitch_field_and_symbols(self):
        import fbvbuild as B
        self.assertEqual(B.pitch_field(22050, 100.7), 206)      # ESNA2K6: field 205 renders 100.7 Hz
        self.assertEqual(B.font_symbols(fake_donor()[('SPEECH_HDR', 256)]), ['$', 'a', 's'])


class Cli(unittest.TestCase):
    def test_refuses_voice_folders(self):
        import fbvbuild as B
        for p in ('dist', 'dist/Voices', 'test32/Voice32', 'build/standalone/Voices'):
            with self.assertRaises(SystemExit):
                B.check_out(os.path.join(PROJECT, p))
        B.check_out(os.path.join(PROJECT, 'build', 'voicebuild'))

    def test_speaker_tag_and_names(self):
        import fbvbuild as B
        self.assertEqual(B.speaker_tag(r'C:\x\cmu_us_bdl_arctic'), 'BDL')
        self.assertEqual(B.speaker_tag('/data/My Voice!'), 'MYVO')
        self.assertEqual(B.SUFFIX[(22050, 16)], '_2K6')
        self.assertEqual(B.SUFFIX[(11025, 8)], '_1K8')

    def test_median_f0(self):
        import fbvbuild as B
        y, _ = voiced_signal(22050, 110, 1.0)
        self.assertAlmostEqual(B.median_f0(y, 22050), 110, delta=2)

    def test_load_drops_front_end_symbols_outside_the_font(self):
        # ESNA2K6's dictionary writes 'chauffeur' with an F, which is not
        # one of its 47 phonemes: the utterance is dropped, not the build
        import fbvbuild as B
        with tempfile.TemporaryDirectory() as d:
            os.mkdir(os.path.join(d, 'wav'))
            with open(os.path.join(d, 'wav', 'u.TextGrid'), 'w') as f:
                f.write(TEXTGRID)
            utts, dropped = B.load(d, ['u'], {'u': r"h\'YF"}, {}, US)
        self.assertEqual(utts, [])
        self.assertEqual(len(dropped), 1)
        self.assertEqual(dropped[0][0], 'u')
        self.assertIn("'F'", dropped[0][1])

    @staticmethod
    def _corpus(root, name, text, n):
        """A one-utterance corpus root/name/wav/u.{txt,wav} (n samples)."""
        d = os.path.join(root, name)
        os.makedirs(os.path.join(d, 'wav'), exist_ok=True)
        with open(os.path.join(d, 'wav', 'u.txt'), 'w') as f:
            f.write(text)
        sf.write(os.path.join(d, 'wav', 'u.wav'), np.zeros(n, np.int16), 16000, subtype='PCM_16')
        return d

    def test_phonetics_cache_is_per_corpus_and_transcript(self):
        import contextlib, io
        from unittest import mock
        import fbvbuild as B
        calls = []

        def transcribe(exe, voice, texts):
            calls.append(list(texts))
            return ['P:' + t for t in texts]
        with tempfile.TemporaryDirectory() as d, contextlib.redirect_stdout(io.StringIO()), \
                mock.patch.object(B.A, 'stage_engine'), mock.patch.object(B.A, 'copy_font'), \
                mock.patch.object(B.A, 'transcribe', transcribe):
            cache, donor = os.path.join(d, 'cache'), os.path.join(d, 'ESNA2K6.DLL')
            os.mkdir(cache)
            one = self._corpus(d, 'one', 'hello one', 10)
            two = self._corpus(d, 'two', 'hello two', 10)
            self.assertEqual(B.phonetics(one, ['u'], cache, d, donor)['u'], 'P:hello one')
            self.assertEqual(B.phonetics(one, ['u'], cache, d, donor)['u'], 'P:hello one')
            self.assertEqual(calls, [['hello one']])                # served from the cache
            self.assertEqual(B.phonetics(two, ['u'], cache, d, donor)['u'], 'P:hello two')
            self.assertEqual(calls[-1], ['hello two'])               # same uid, other corpus
            self._corpus(d, 'two', 'hello again', 10)
            self.assertEqual(B.phonetics(two, ['u'], cache, d, donor)['u'], 'P:hello again')
            self.assertEqual(len(calls), 3)                          # edited transcript

    def test_pitch_marks_cache_is_per_corpus_and_wav(self):
        import contextlib, io
        from unittest import mock
        import fbvbuild as B
        calls = []

        def marks(x, sr):
            calls.append(len(x))
            return np.array([0, len(x)], np.int64)
        with tempfile.TemporaryDirectory() as d, contextlib.redirect_stdout(io.StringIO()), \
                mock.patch.object(B, 'get_pitchmarks', marks):
            cache = os.path.join(d, 'cache')
            os.mkdir(cache)
            one = self._corpus(d, 'one', 'x', 100)
            two = self._corpus(d, 'two', 'x', 200)
            self.assertEqual(list(B.pitch_marks(one, ['u'], cache)['u']), [0, 100])
            self.assertEqual(list(B.pitch_marks(one, ['u'], cache)['u']), [0, 100])
            self.assertEqual(calls, [100])                           # served from the cache
            self.assertEqual(list(B.pitch_marks(two, ['u'], cache)['u']), [0, 200])
            self._corpus(d, 'two', 'x', 300)                          # re-recorded: new size
            self.assertEqual(list(B.pitch_marks(two, ['u'], cache)['u']), [0, 300])
            w = os.path.join(two, 'wav', 'u.wav')
            st = os.stat(w)
            os.utime(w, ns=(st.st_atime_ns, st.st_mtime_ns + 10 ** 9))   # same size, touched
            B.pitch_marks(two, ['u'], cache)
            self.assertEqual(calls, [100, 200, 300, 300])


if __name__ == '__main__':
    unittest.main()
