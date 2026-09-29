"""Unpack a Microsoft EXEPACK'd DOS program by running its own unpacker stub in
a CPU emulator and stopping when it jumps to the real entry point.

  python unexepack.py IN.EXE OUT.BIN     (OUT = unpacked image, loaded at 0)

Prints the real entry point and initial SS:SP; the image is position-dependent
only through segment values the stub has already relocated for LOAD."""
import struct
import sys
from unicorn import Uc, UC_ARCH_X86, UC_MODE_16, UC_HOOK_CODE
from unicorn.x86_const import (UC_X86_REG_CS, UC_X86_REG_IP, UC_X86_REG_DS, UC_X86_REG_ES,
                               UC_X86_REG_SS, UC_X86_REG_SP)

LOAD = 0x1000
PSP = LOAD - 0x10


def unpack(path):
    x = open(path, 'rb').read()
    h = struct.unpack_from('<14H', x, 0)
    img = x[h[4] * 16:(h[2] - 1) * 512 + (h[1] or 512)]
    mu = Uc(UC_ARCH_X86, UC_MODE_16)
    mu.mem_map(0, 0x110000)
    mu.mem_write(LOAD * 16, img)
    for r, v in ((UC_X86_REG_DS, PSP), (UC_X86_REG_ES, PSP), (UC_X86_REG_SS, LOAD + h[7]),
                 (UC_X86_REG_SP, h[8]), (UC_X86_REG_CS, LOAD + h[11])):
        mu.reg_write(r, v)
    stub = (LOAD + h[11]) * 16
    real_ip, real_cs = struct.unpack_from('<HH', img, h[11] * 16)   # EXEPACK header: IP, CS
    entry = (LOAD + real_cs) * 16 + real_ip
    state = {}

    def hook(mu, addr, size, _):
        # the stub first moves itself up in memory, so wait for the real entry
        state['entry'] = (mu.reg_read(UC_X86_REG_CS) - LOAD, mu.reg_read(UC_X86_REG_IP))
        state['stack'] = (mu.reg_read(UC_X86_REG_SS) - LOAD, mu.reg_read(UC_X86_REG_SP))
        mu.emu_stop()
    mu.hook_add(UC_HOOK_CODE, hook, begin=entry, end=entry)
    mu.emu_start(stub + h[10], 0, count=50_000_000)
    size = max(len(img), state['stack'][0] * 16 + state['stack'][1])
    return bytes(mu.mem_read(LOAD * 16, size)), state


if __name__ == '__main__':
    data, st = unpack(sys.argv[1])
    open(sys.argv[2], 'wb').write(data)
    print(f"{sys.argv[1]}: unpacked {len(data)} bytes; real entry {st['entry'][0]:04x}:{st['entry'][1]:04x}, "
          f"SS:SP {st['stack'][0]:04x}:{st['stack'][1]:04x}")
