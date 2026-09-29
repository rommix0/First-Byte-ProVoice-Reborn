"""Locate and decode the SmoothTalker 3.5 voice embedded in SBTALKER.EXE
(Creative's Dr. Sbaitso engine).  Same layout as the V3 .DMI/.INS/.PCM files
(see dosvoice.py) minus their headers, and PCM addressed in 64 KB segments:

  57488  demi-diphone tables, 2 x 48 x 48 u16: INS byte offsets indexed
         [previous phoneme * 48 + current]; table 0 = left half, table 1 =
         right half; 0xFFFF = play nothing (engine code at CS 0C60:0588)
  66704  Huffman tables (256 signed deltas + 256 code lengths)
  67216  instruction lists: {u16 segment, u16 offset, u8 status, u8 samples},
         each list ended by u16 0xFFFF
  82560  Huffman-coded DPCM audio to end of file

Verified: every waveform decodes to exactly the bytes up to the next one.
"""
import struct
from dosvoice import decode

P = 48
DEMI, HUFF, INS, PCM = 57488, 66704, 67216, 82560


def load(path):
    x = open(path, 'rb').read()
    demi = struct.unpack_from(f'<{2 * P * P}H', x, DEMI)
    dmi = {'values': [v - 256 if v > 127 else v for v in x[HUFF:HUFF + 256]],
           'lengths': list(x[HUFF + 256:HUFF + 512])}
    ins, p, blob = {}, 0, x[INS:PCM]
    lists = {}          # INS byte offset of list start -> [records]
    cur = []
    start = 0
    while p + 6 <= len(blob):
        if struct.unpack_from('<H', blob, p)[0] == 0xffff:
            lists[start] = cur
            cur, p = [], p + 2
            start = p
        else:
            cur.append(struct.unpack_from('<HHBB', blob, p))
            p += 6
    return dict(demi=demi, dmi=dmi, lists=lists, pcm=x[PCM:], raw=x)


def waveforms(v):
    """Decode every stored waveform -> {linear address: [8-bit samples]},
    including the few trailing samples no instruction plays."""
    played = {}
    for recs in v['lists'].values():
        for seg, off, st, n in recs:
            a = seg * 65536 + off
            played[a] = max(played.get(a, 0), n)
    addrs = sorted(played)
    out = {}
    for a, b in zip(addrs, addrs[1:] + [None]):
        n = played[a]
        s, used = decode(v['pcm'], a, n, v['dmi'])
        if b is not None:        # the last waveform is followed by non-voice data
            k, s2, u2 = n, s, used
            while u2 < b - a and k < n + 40:
                k += 1
                s2, u2 = decode(v['pcm'], a, k, v['dmi'])
            while u2 == b - a and decode(v['pcm'], a, k + 1, v['dmi'])[1] == b - a:
                k += 1
                s2, u2 = decode(v['pcm'], a, k, v['dmi'])
            if u2 == b - a:
                s = s2
        out[a] = s
    return out
