"""Read the voice in a SmoothTalker 2.2 driver (V2DAC.EXE male / V2FDAC.EXE
female, 1988) after EXEPACK unpacking (see unexepack.py).

The resident code (INT 7Dh male / 7Fh female, handler CS:0780) plays, for each
phoneme, the list transition[prev][cur] and then phoneme[cur] (US 4,692,941's
phoneme-and-transition model).  Offsets are relative to the image start and
are located from the handler's own references (see locate()):

  VOL    10 x 256-byte volume/output tables
  TRANS  48 x 48 u16 list offsets, [prev * 48 + cur], 0xFFFF = none
  PHON   48 u16 list offsets for each phoneme's steady part, 0xFFFF = none
  LISTS  records {u16 waveform offset, u8 samples, u8 flags}; u16 0xFFFF ends
         a list.  flags: 0x80 voiced (period repeated/pitch-adjusted),
         0x40 blend with the previous period
  WAVES  raw 8-bit waveform samples (no compression)
"""
import re
import struct


def locate(d):
    """Find the table bases from the synthesizer's instructions."""
    def imm(pattern):
        m = re.search(pattern, d, re.S)
        return struct.unpack_from('<H', m.group(1))[0] if m else None
    trans = imm(rb'\x8b\xb5(..)\xc6\x06..\x00\xe8')            # mov si,[di+TRANS]; mov byte [..],0; call
    phon = imm(rb'\x8b\xb5(..)\xc6\x06..\x01\xe8')             # mov si,[di+PHON];  mov byte [..],1; call
    lists = imm(rb'\x8d\x9c(..)\x81\x3f\xff\xff')              # lea bx,[si+LISTS]; cmp word [bx],0FFFFh
    waves = imm(rb'\x8d\xb5(..)\x8d\x3e')                      # lea si,[di+WAVES]; lea di,[buf]
    vol = imm(rb'\x86\xdf\x8d\x9f(..)')                        # xchg bh,bl; lea bx,[bx+VOL]
    return dict(trans=trans, phon=phon, lists=lists, waves=waves, vol=vol)


def load(path):
    d = open(path, 'rb').read()
    L = locate(d)
    trans = struct.unpack_from('<2304H', d, L['trans'])
    phon = struct.unpack_from('<48H', d, L['phon'])
    lists = {}
    for off in set(trans) | set(phon):
        if off == 0xffff:
            continue
        recs, p = [], L['lists'] + off
        while struct.unpack_from('<H', d, p)[0] != 0xffff:
            w, n, fl = struct.unpack_from('<HBB', d, p)
            recs.append((w, n, fl))
            p += 4
        lists[off] = recs
    return dict(d=d, loc=L, trans=trans, phon=phon, lists=lists)


def wave(v, w, n):
    base = v['loc']['waves'] + w
    return v['d'][base:base + n]
