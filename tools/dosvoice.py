"""Reader for First Byte DOS-era voice files (Smooth Talker / SBTALKER / early
Monologue): NAME.DMI (header + demi-diphone tables + Huffman table),
NAME.INS (instruction lists), NAME.PCM (Huffman-coded sample deltas).

Formats per US 4,833,718 / 4,852,168 and the files themselves:
  DMI  u16 magic 0x8003, u16 phonemes P, u16 rate, u16 bits, u16 pitch,
       2*P*P u16 demi-diphone entries (0xFFFF = none),
       u16, then a 256-byte Huffman value table (signed deltas) and a
       256-byte code-length table, both indexed by the next 8 stream bits.
  INS  instruction lists of 6-byte records {u16 page, u16 offset, u8 status,
       u8 samples}, each list ended by a lone u16 0xFFFF.  DMI entries are
       byte offsets of list starts in INS.  status 0x84 / 0x04 (voiced bit
       0x80) became the low bits of the 32-bit INST flags.
  PCM  4096-byte pages; a waveform starts at page*4096 + offset.  Samples
       are 8-bit unsigned, first-order DPCM from 128, each delta Huffman-coded
       MSB-first (codes of 4-8 bits; length 16 = escape + 8-bit literal).
       A stored waveform may run a few samples past the longest play length.

Verified on V3ENG8K, V4ENG8K, V4ENG11K: decoding every waveform consumes
exactly the bytes up to the next waveform (0 exceptions) and stays in 0..255.
"""
import struct


def read_dmi(path):
    d = open(path, 'rb').read()
    magic, P, rate, bits, pitch = struct.unpack_from('<Hhhhh', d, 0)
    demi = struct.unpack_from(f'<{2 * P * P}H', d, 10)
    t = d[10 + 4 * P * P + 2:]
    values = [v - 256 if v > 127 else v for v in t[:256]]
    lengths = list(t[256:512])
    return dict(magic=magic, phonemes=P, rate=rate, bits=bits, pitch=pitch,
                demi=demi, values=values, lengths=lengths)


def read_ins(path):
    """Sequential parse -> list of (file offset, record); record is None for an
    end-of-list marker (a lone u16 0xFFFF), else (u16 bank, u16 addr, status, n)."""
    d = open(path, 'rb').read()
    out, p = [], 0
    while p + 1 < len(d):
        if struct.unpack_from('<H', d, p)[0] == 0xffff:
            out.append((p, None))
            p += 2
        else:
            out.append((p, struct.unpack_from('<HHBB', d, p)))
            p += 6
    return out


class Bits:
    def __init__(self, data, pos):
        self.d, self.bit = data, pos * 8

    def peek8(self):
        i, s = divmod(self.bit, 8)
        w = (self.d[i] << 16 | self.d[i + 1] << 8 | self.d[i + 2]) if i + 2 < len(self.d) else 0
        return (w >> (16 - s)) & 0xff

    def take(self, n):
        self.bit += n


def decode(pcm, addr, n, dmi, start=128, order=1):
    """Decode n samples at byte address addr.  Returns (samples, bytes used)."""
    b = Bits(pcm, addr)
    out, s1, s2 = [], start, start
    for _ in range(n):
        k = b.peek8()
        ln = dmi['lengths'][k]
        if ln == 16:                 # escape: next 8 bits are a literal delta
            b.take(8)
            v = b.peek8()
            v = v - 256 if v > 127 else v
            b.take(8)
        else:
            v = dmi['values'][k]
            b.take(ln)
        s = (s1 + v) if order == 1 else (2 * s1 - s2 + v)
        s2, s1 = s1, s
        out.append(s)
    return out, (b.bit + 7) // 8 - addr
