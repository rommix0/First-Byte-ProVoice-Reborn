"""Run a real SmoothTalker 2.2 driver (V2DAC male / V2FDAC female, EXEPACK-
unpacked by unexepack.py, which relocates for segment 1000h) in a CPU emulator
and capture its output.  The resident synthesizer (CS:0780 male, 077E female; far pascal call:
params volume, speed, pitch, flag, far ptr to a length-prefixed phoneme
string; retf 0Ch) is called directly.  With no Tandy sound and no card at
208h/210h+ it writes 8-bit samples to a Covox-style DAC on LPT1 (the port in
BIOS data 0040:0008); those OUTs are the captured samples.

  python st22emu.py male|female "PHONEMES" out.wav
"""
import struct
import sys
import wave
from unicorn import Uc, UC_ARCH_X86, UC_MODE_16, UC_HOOK_CODE, UC_HOOK_INTR, UC_HOOK_INSN
from unicorn.x86_const import (UC_X86_REG_AX, UC_X86_REG_SP, UC_X86_REG_CS, UC_X86_REG_DS,
                               UC_X86_REG_ES, UC_X86_REG_SS, UC_X86_REG_EFLAGS,
                               UC_X86_INS_IN, UC_X86_INS_OUT)

ROOT = r'C:\Users\abart\Desktop\First Byte ProVoice\other voices\unpacked'
LOAD, STK, DONE, LPT = 0x1000, 0x8000, 0x9100, 0x378
RATE = 8523


class ST22:
    def __init__(self, which):
        img = open(rf'{ROOT}\{"V2DAC" if which == "male" else "V2FDAC"}.BIN', 'rb').read()
        self.mu = mu = Uc(UC_ARCH_X86, UC_MODE_16)
        mu.mem_map(0, 0x110000)
        # The per-sample pacing loop polls the PIT (in al,40h / or al,al / jns);
        # it only sets real-time speed, so the emulated copy skips the branch.
        # The PIT timing loops (per-sample pacing, and a tick-count delay used by
        # the card probe) only set real-time speed.  Port reads don't reach our
        # IN hook in this unicorn build, so the emulated copy is patched: the
        # pacing read becomes "mov al,80h" (period elapsed) and the delay returns.
        img = bytearray(img)
        p = img.find(b'\xe4\x40\x0a\xc0\x79')
        assert p > 0, 'pacing loop not found'
        img[p:p + 2] = b'\xb0\x80'
        q = img.find(b'\x2b\xc1\xf7\xd8\x3b\xc3\x7c')         # sub ax,cx; neg ax; cmp ax,bx; jl
        assert q > 0, 'delay loop not found'
        start = img.rfind(b'\x50\x51\xe8', 0, q)               # push ax; push cx; call ...
        img[start] = 0xc3                                     # ret
        # handler address from the installer: lea dx,[HANDLER]; mov ax,25xxh (set vector)
        m = img.find(b'\x8d\x16')
        while m >= 0 and img[m + 4:m + 6] not in (b'\xb8\x7d', b'\xb8\x7f'):
            m = img.find(b'\x8d\x16', m + 1)
        assert m >= 0 and img[m + 6] == 0x25, 'handler not found'
        self.handler = struct.unpack_from('<H', img, m + 2)[0]
        mu.mem_write(LOAD * 16, bytes(img))
        mu.mem_write(0x408, struct.pack('<H', LPT))          # BIOS: LPT1 base
        mu.mem_write(0xFFFFE, b'\xfc')                       # PC/AT model byte (not Tandy)
        mu.mem_write(DONE * 16, b'\xf4')
        self.samples = bytearray()
        mu.hook_add(UC_HOOK_INTR, self._intr)
        mu.hook_add(UC_HOOK_INSN, self._in, None, 1, 0, UC_X86_INS_IN)
        mu.hook_add(UC_HOOK_INSN, self._out, None, 1, 0, UC_X86_INS_OUT)
        mu.hook_add(UC_HOOK_CODE, lambda m, a, s, u: m.emu_stop(), begin=DONE * 16, end=DONE * 16)

    def _intr(self, mu, intno, _):
        fl = mu.reg_read(UC_X86_REG_EFLAGS)
        if intno == 0x16:
            mu.reg_write(UC_X86_REG_EFLAGS, fl | 0x40)       # no key waiting
        elif intno == 0x1a:
            mu.reg_write(UC_X86_REG_AX, 0xff00)              # no Tandy sound

    def _in(self, mu, port, size, _):
        return 0x80 if port == 0x40 else 0                    # PIT: sample period elapsed

    def _out(self, mu, port, size, value, _):
        if port == LPT:
            self.samples.append(value & 0xff)

    def say(self, phonemes, volume=5, speed=5, pitch=5, flag=0):
        mu, p = self.mu, phonemes.encode('latin-1')
        mu.mem_write(STK * 16 + 0x100, bytes([len(p)]) + p)
        args = struct.pack('<HHHHHHHH', 0, DONE, volume, speed, pitch, flag, 0x100, STK)
        sp = 0xf000
        mu.mem_write(STK * 16 + sp, args)
        mu.reg_write(UC_X86_REG_SS, STK)
        mu.reg_write(UC_X86_REG_SP, sp)
        for r in (UC_X86_REG_CS, UC_X86_REG_DS, UC_X86_REG_ES):
            mu.reg_write(r, LOAD)
        self.samples.clear()
        mu.emu_start(LOAD * 16 + self.handler, DONE * 16 + 1, count=500_000_000)
        return bytes(self.samples)


# ProVoice phonetic symbol -> SmoothTalker 2.2 notation (same choices as dosport.ST2)
TO_ST2 = {'i': 'IY', 'I': 'IH', '!': 'IH', '+': 'IY', 'E': 'EH', '@': 'AE', '^': 'AH', '%': 'AX',
          'a': 'AA', 'U': 'UH', 'u': 'UW', 'o': 'OW', 'c': 'AO', 'R': 'ER', '&': 'ER', 'Y': 'AY',
          'e': 'EY', 'O': 'OY', 'A': 'AW', 'L': 'l', 'D': 'DH', 'H': 'TH', 'S': 'SH', 'Z': 'ZH',
          'N': 'NG', 'P': 'p', 'T': 't', 'K': 'k', 'X': 'd'}


def from_provoice(phon):
    """ProVoice phonetics (as TextToPhonetics returns) -> 2.2 phoneme string,
    dropping ProVoice's backslash commands and stress marks."""
    import re
    s = re.sub(r"\\(?:\^|D?\d+[A-Z])", ' ', phon)       # word breaks, pitch/pause commands
    s = re.sub(r"\\[-']", '', s)                         # stress marks inside words
    out = []
    for ch in s:
        if ch in TO_ST2:
            out.append(TO_ST2[ch])
        elif ch.isalpha():
            out.append(ch)
        elif ch == ' ' and out and out[-1] != ' ':
            out.append(' ')
    return ''.join(out).strip()


if __name__ == '__main__':
    which, ph, dst = sys.argv[1:4]
    pcm = ST22(which).say(ph)
    w = wave.open(dst, 'wb')
    w.setnchannels(1); w.setsampwidth(1); w.setframerate(RATE); w.writeframes(pcm); w.close()
    print(f'{which}: {len(pcm)} samples ({len(pcm) / RATE:.2f} s)')
