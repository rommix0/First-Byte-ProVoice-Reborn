"""Run the real Dr. Sbaitso engine (SBTALKER.EXE, SmoothTalker 3.5) in a CPU
emulator and capture what it says: the phoneme string its text layer produces
(with its own pitch/speed/pause marks) and the 8-bit samples it sends to the
audio driver.

  python sbemu.py "text" [out.wav] [--params=gender,tone,volume,pitch,speed]

The program is started exactly as "SBTALKER /dBLASTER" under a minimal DOS
(the services its installer uses), loads the real BLASTER.DRV through EXEC
load-overlay, and goes resident; its install builds the synthesizer's volume
tables and driver links.  Then, as Creative's CTTS.DRV does:
  * INT 2Fh AX=FBFB -> struct at CS:01CE whose far entry (CS:0AE2) takes
    AL=1 init, AL=2 set parameters (words at buffer+200h), AL=0 translate text
    to phonemes (buffer+100h), AL=7 say text (length-prefixed, buffer CS:01EE).
  * The driver's entry 0 receives each final 8-bit sample in AL; it is
    intercepted there (recorded, then returned from) instead of doing DMA.
"""
import os
import struct
import sys
import wave
from unicorn import (Uc, UC_ARCH_X86, UC_MODE_16, UC_HOOK_CODE, UC_HOOK_INTR, UC_HOOK_INSN,
                     UC_HOOK_MEM_WRITE)
from unicorn.x86_const import (UC_X86_REG_AX, UC_X86_REG_BX, UC_X86_REG_CX, UC_X86_REG_DX,
                               UC_X86_REG_SI, UC_X86_REG_DI, UC_X86_REG_SP, UC_X86_REG_CS,
                               UC_X86_REG_DS, UC_X86_REG_ES, UC_X86_REG_SS, UC_X86_REG_IP,
                               UC_X86_REG_EFLAGS, UC_X86_INS_IN, UC_X86_INS_OUT)

HERE = os.path.dirname(os.path.abspath(__file__))
VOICES = os.path.join(HERE, '..', 'other voices')
EXE = os.path.join(VOICES, 'SBTALKER.EXE')
ENV_SEG, PSP = 0x0700, 0x0800
LOAD = PSP + 0x10          # EXE image segment
STK, DONE = 0x9000, 0x9100  # our caller's stack / return sentinel
TOP = 0x9000               # end of DOS memory arena
SPEECH_SEG = 0x0C60        # speech code segment (image-relative)
DATA_SEG = 0x28D4          # synthesizer data segment (image-relative)
SYNTH = 0x013E             # phoneme-string synthesizer entry in SPEECH_SEG
RATE = 8062                # 1193182 / 148 (engine's PIT divisor)
SB = 0x220


def load_exe(mu, data, seg, reloc_base):
    """Write an MZ image at seg:0, adding reloc_base to every relocation."""
    hsize = struct.unpack_from('<H', data, 8)[0] * 16
    pages, last = struct.unpack_from('<HH', data, 4)[::-1]
    size = (pages - 1) * 512 + (last or 512) - hsize if pages else len(data) - hsize
    img = bytearray(data[hsize:hsize + size])
    nrel, relo = struct.unpack_from('<H', data, 6)[0], struct.unpack_from('<H', data, 0x18)[0]
    for i in range(nrel):
        off, s = struct.unpack_from('<HH', data, relo + 4 * i)
        p = s * 16 + off
        struct.pack_into('<H', img, p, (struct.unpack_from('<H', img, p)[0] + reloc_base) & 0xffff)
    mu.mem_write(seg * 16, bytes(img))
    return len(img)


class Sbaitso:
    def __init__(self, trace_tables=False):
        self.mu = mu = Uc(UC_ARCH_X86, UC_MODE_16)
        mu.mem_map(0, 0x110000)
        x = open(EXE, 'rb').read()
        size = load_exe(mu, x, LOAD, LOAD)
        hdr = struct.unpack_from('<14H', x, 0)
        # environment + PSP
        env = b'BLASTER=A220 I7 D1 T3\0COMSPEC=C:\\COMMAND.COM\0\0\x01\0C:\\SBTALKER.EXE\0'
        mu.mem_write(ENV_SEG * 16, env)
        psp = bytearray(256)
        psp[0:2] = b'\xcd\x20'
        struct.pack_into('<H', psp, 2, TOP)
        struct.pack_into('<H', psp, 0x2c, ENV_SEG)
        tail = b' /dBLASTER'
        psp[0x80] = len(tail)
        psp[0x81:0x81 + len(tail) + 1] = tail + b'\r'
        mu.mem_write(PSP * 16, bytes(psp))
        # DOS memory control block for the program's block (the installer reads
        # its size at MCB:3 and grows/shrinks the block with AH=4Ah)
        self._mcb(PSP, 0x10 + (size + 15) // 16 + hdr[6])   # PSP + image + max alloc (as DOS does)
        self.mem_next = TOP
        self.files, self.next_handle, self.log = {}, 5, []
        self.samples, self.phonemes, self.unhandled = bytearray(), [], set()
        self.table_writers = {}
        self.drv_seg = None
        self.resident = False
        mu.mem_write(DONE * 16, b'\xf4')
        mu.hook_add(UC_HOOK_INTR, self._intr)
        mu.hook_add(UC_HOOK_INSN, self._in, None, 1, 0, UC_X86_INS_IN)
        mu.hook_add(UC_HOOK_INSN, self._out, None, 1, 0, UC_X86_INS_OUT)
        mu.hook_add(UC_HOOK_CODE, self._done, begin=DONE * 16, end=DONE * 16)
        base = (LOAD + SPEECH_SEG) * 16
        mu.hook_add(UC_HOOK_CODE, self._synth, begin=base + SYNTH, end=base + SYNTH)
        if trace_tables:
            t = (LOAD + DATA_SEG) * 16 + 0x942
            mu.hook_add(UC_HOOK_MEM_WRITE, self._tw, begin=t, end=t + 0xa00)
        # run the installer: "SBTALKER /dBLASTER"
        for r, v in ((UC_X86_REG_DS, PSP), (UC_X86_REG_ES, PSP), (UC_X86_REG_SS, LOAD + hdr[7]),
                     (UC_X86_REG_SP, hdr[8]), (UC_X86_REG_CS, LOAD + hdr[11])):
            mu.reg_write(r, v)
        mu.emu_start((LOAD + hdr[11]) * 16 + hdr[10], 0, count=200_000_000)
        if not self.resident:
            raise RuntimeError(f'installer did not go resident; DOS log: {self.log[-12:]}')
        # hook the loaded driver's entry 0 (per-sample output)
        mu.hook_add(UC_HOOK_CODE, self._sample, begin=self.drv_seg * 16, end=self.drv_seg * 16)
        self.call(1)

    def _mcb(self, seg, paras, last=True):
        self.mu.mem_write((seg - 1) * 16, (b'Z' if last else b'M') + struct.pack('<HH', PSP, paras))

    def _mcb_size(self, seg):
        return struct.unpack('<H', self.mu.mem_read((seg - 1) * 16 + 3, 2))[0]

    # ------------------------------------------------------------------ hooks
    def _tw(self, mu, access, addr, size, value, _):
        k = (mu.reg_read(UC_X86_REG_CS), mu.reg_read(UC_X86_REG_IP))
        self.table_writers[k] = self.table_writers.get(k, 0) + 1

    def _sample(self, mu, addr, size, _):
        self.samples.append(mu.reg_read(UC_X86_REG_AX) & 0xff)
        ss, sp = mu.reg_read(UC_X86_REG_SS), mu.reg_read(UC_X86_REG_SP)
        ip, cs = struct.unpack('<HH', mu.mem_read(ss * 16 + sp, 4))
        mu.reg_write(UC_X86_REG_SP, sp + 4)      # emulate retf: skip the DMA path
        mu.reg_write(UC_X86_REG_CS, cs)
        mu.reg_write(UC_X86_REG_IP, ip)

    def _synth(self, mu, addr, size, _):
        ss, sp = mu.reg_read(UC_X86_REG_SS), mu.reg_read(UC_X86_REG_SP)
        off, seg = struct.unpack('<HH', mu.mem_read(ss * 16 + sp + 0x0c, 4))
        n = mu.mem_read(seg * 16 + off, 1)[0]
        params = struct.unpack('<4H', mu.mem_read(ss * 16 + sp + 4, 8))
        self.phonemes.append((bytes(mu.mem_read(seg * 16 + off + 1, n)).decode('latin-1'), params))

    def _done(self, mu, addr, size, _):
        mu.emu_stop()

    def _in(self, mu, port, size, _):
        return {SB + 0xA: 0xAA, SB + 0xE: 0xFF, SB + 0xC: 0x00}.get(port, 0)

    def _out(self, mu, port, size, value, _):
        pass

    def _str(self, seg, off, term=0):
        b = bytes(self.mu.mem_read(seg * 16 + off, 128))
        return b.split(bytes([term]))[0].decode('latin-1')

    def _intr(self, mu, intno, _):
        g = mu.reg_read
        ax, bx, cx, dx = g(UC_X86_REG_AX), g(UC_X86_REG_BX), g(UC_X86_REG_CX), g(UC_X86_REG_DX)
        ds, es = g(UC_X86_REG_DS), g(UC_X86_REG_ES)
        ah, al = ax >> 8, ax & 0xff
        fl = g(UC_X86_REG_EFLAGS) & ~1
        w = mu.reg_write

        def ok(**regs):
            for r, v in regs.items():
                w(getattr(sys.modules['unicorn.x86_const'], 'UC_X86_REG_' + r.upper()), v & 0xffff)
            w(UC_X86_REG_EFLAGS, fl)

        def err(code):
            w(UC_X86_REG_AX, code)
            w(UC_X86_REG_EFLAGS, fl | 1)

        if intno == 0x16:
            w(UC_X86_REG_EFLAGS, fl | 0x40)                  # no key waiting
            return
        if intno == 0x2f:
            return                                           # nothing else resident
        if intno != 0x21:
            self.unhandled.add((hex(intno), hex(ah)))
            return
        self.log.append(hex(ah))
        if ah == 0x30:
            ok(ax=0x0005, bx=0)                              # DOS 5.0
        elif ah in (0x50,):
            ok()
        elif ah in (0x51, 0x62):
            ok(bx=PSP)
        elif ah == 0x19:
            ok(ax=(ax & 0xff00) | 2)
        elif ah == 0x1a:
            ok()
        elif ah == 0x35:
            off, seg = struct.unpack('<HH', mu.mem_read(al * 4, 4))
            ok(bx=off, es=seg)
        elif ah == 0x25:
            mu.mem_write(al * 4, struct.pack('<HH', dx, ds))
            ok()
        elif ah == 0x09:
            self.log.append('print: ' + self._str(ds, dx, ord('$')))
            ok()
        elif ah == 0x4a:                                     # resize block ES to BX paras
            limit = (TOP if es == PSP else self.mem_next) - es
            if bx > limit:
                err(8); w(UC_X86_REG_BX, limit)
            else:
                self._mcb(es, bx); ok()
        elif ah == 0x48:                                     # allocate BX paragraphs
            start = PSP + self._mcb_size(PSP) + 1
            seg = max(start, getattr(self, 'alloc_next', start)) + 1
            if seg + bx > TOP:
                err(8); w(UC_X86_REG_BX, max(0, TOP - seg))
            else:
                self._mcb(seg, bx); self.alloc_next = seg + bx; ok(ax=seg)
        elif ah == 0x49:
            ok()
        elif ah == 0x3d:                                     # open
            name = self._str(ds, dx)
            self.log.append('open ' + name)
            path = os.path.join(VOICES, os.path.basename(name.replace('\\', '/')))
            if os.path.isfile(path):
                h = self.next_handle; self.next_handle += 1
                self.files[h] = [open(path, 'rb').read(), 0]
                ok(ax=h)
            else:
                err(2)
        elif ah == 0x3f:                                     # read
            f = self.files.get(bx)
            if not f: return err(6)
            data = f[0][f[1]:f[1] + cx]; f[1] += len(data)
            mu.mem_write(ds * 16 + dx, data)
            ok(ax=len(data))
        elif ah == 0x42:                                     # lseek
            f = self.files.get(bx)
            if not f: return err(6)
            off = (cx << 16) | dx
            f[1] = [off, f[1] + off, len(f[0]) + off][al]
            ok(ax=f[1] & 0xffff, dx=f[1] >> 16)
        elif ah == 0x3e:
            self.files.pop(bx, None); ok()
        elif ah == 0x44:
            ok(dx=0x80 if bx < 5 else 0)
        elif ah == 0x40:
            if bx in (1, 2):
                self.log.append('write: ' + bytes(mu.mem_read(ds * 16 + dx, cx)).decode('latin-1'))
            ok(ax=cx)
        elif ah == 0x4b and al == 3:                         # EXEC: load overlay
            name = self._str(ds, dx)
            self.log.append('overlay ' + name)
            path = os.path.join(VOICES, os.path.basename(name.replace('\\', '/')))
            if not os.path.isfile(path): return err(2)
            seg, factor = struct.unpack('<HH', mu.mem_read(es * 16 + bx, 4))
            load_exe(mu, open(path, 'rb').read(), seg, factor)
            self.drv_seg = seg
            ok()
        elif ah == 0x31:                                     # terminate and stay resident
            self.resident = True
            mu.emu_stop()
        elif ah == 0x4c:
            self.log.append(f'exit {al}')
            mu.emu_stop()
        else:
            self.unhandled.add(('int21', hex(ah)))
            ok()

    # ------------------------------------------------------------------ calls
    def call(self, al, limit=400_000_000):
        mu = self.mu
        off, seg = struct.unpack('<HH', mu.mem_read(LOAD * 16 + 0x1d2, 4))
        mu.reg_write(UC_X86_REG_SS, STK)
        sp = 0xfff0 - 4
        mu.mem_write(STK * 16 + sp, struct.pack('<HH', 0, DONE))
        mu.reg_write(UC_X86_REG_SP, sp)
        mu.reg_write(UC_X86_REG_AX, al)
        for r in (UC_X86_REG_DS, UC_X86_REG_ES):
            mu.reg_write(r, seg)
        mu.reg_write(UC_X86_REG_CS, seg)
        mu.emu_start(seg * 16 + off, DONE * 16 + 1, count=limit)

    def buffer(self, data):
        self.mu.mem_write(LOAD * 16 + 0x1EE, data)

    def set_params(self, gender=0, tone=0, volume=9, pitch=5, speed=5):
        self.mu.mem_write(LOAD * 16 + 0x1EE + 0x200,
                          struct.pack('<5H', gender, tone, volume, pitch, speed))
        self.call(2)

    def translate(self, text):
        """AL=0: English -> SmoothTalker phoneme string (buffer+100h), no audio."""
        t = text.encode('latin-1')[:255]
        self.buffer(bytes([len(t)]) + t)
        self.call(0)
        out = self.mu.mem_read(LOAD * 16 + 0x1EE + 0x100, 256)
        return bytes(out[1:1 + out[0]]).decode('latin-1')

    def say(self, text):
        t = text.encode('latin-1')[:255]
        self.buffer(bytes([len(t)]) + t)
        self.samples.clear()
        self.phonemes.clear()
        self.call(7)
        return bytes(self.samples)


if __name__ == '__main__':
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    p = dict(gender=0, tone=0, volume=9, pitch=5, speed=5)
    for a in sys.argv[1:]:
        if a.startswith('--params='):
            p = dict(zip(p, map(int, a.split('=', 1)[1].split(','))))
    s = Sbaitso()
    s.set_params(**p)
    pcm = s.say(args[0])
    for ph, prm in s.phonemes:
        print('phonemes:', ph, ' params:', prm)
    print(f'{len(pcm)} samples ({len(pcm) / RATE:.2f} s at {RATE} Hz); other interrupts: {sorted(s.unhandled)}')
    if len(args) > 1:
        w = wave.open(args[1], 'wb')
        w.setnchannels(1); w.setsampwidth(1); w.setframerate(RATE)
        w.writeframes(pcm)
        w.close()
