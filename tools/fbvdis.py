"""Static analysis of FBVTV32.DLL (ProVoice 2.12 engine, MSVC 4.2 build) as the
first step of decompiling it to C.

Recursive-descent disassembly seeded from the exports, the entry point and
every relocation that points into .text (function pointers, jump tables).
The relocation table marks every absolute address in the image, so code and
data separate cleanly: a .text relocation target that sits inside a
`jmp [reg*4 + table]` table is a switch case, anything else is a function.

  python fbvdis.py DLL OUTDIR

writes OUTDIR/functions.txt (one line per function: address, size, name,
callers/callees, imports and strings used) and OUTDIR/asm/<addr>.asm.
"""
import collections
import os
import re
import struct
import sys

import capstone
import pefile

from capstone import x86_const as X


class Image:
    def __init__(self, path):
        self.pe = pe = pefile.PE(path)
        self.base = pe.OPTIONAL_HEADER.ImageBase
        self.mem = pe.get_memory_mapped_image()
        text = next(s for s in pe.sections if s.Name.startswith(b'.text'))
        self.t0 = self.base + text.VirtualAddress
        self.t1 = self.t0 + text.Misc_VirtualSize
        self.imports = {i.address: i.name.decode() for e in pe.DIRECTORY_ENTRY_IMPORT for i in e.imports}
        self.exports = {self.base + e.address: e.name.decode() for e in pe.DIRECTORY_ENTRY_EXPORT.symbols}
        self.entry = self.base + pe.OPTIONAL_HEADER.AddressOfEntryPoint
        self.relocs = set()                         # addresses of relocated dwords
        for blk in pe.DIRECTORY_ENTRY_BASERELOC:
            for e in blk.entries:
                if e.type == 3:
                    self.relocs.add(self.base + e.rva)
        self.md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
        self.md.detail = True

    def dword(self, va):
        return struct.unpack_from('<I', self.mem, va - self.base)[0]

    def in_text(self, va):
        return self.t0 <= va < self.t1

    def string_at(self, va):
        if not (self.base <= va < self.base + len(self.mem)) or self.in_text(va):
            return None
        s = self.mem[va - self.base:va - self.base + 200].split(b'\0')[0]
        if len(s) >= 3 and all(32 <= c < 127 or c in (9, 10, 13) for c in s):
            return s.decode('latin-1')
        return None

    def insn(self, va):
        off = va - self.base
        return next(self.md.disasm(self.mem[off:off + 16], va), None)


def analyse(img):
    """Return (functions {start: set(instruction addrs)}, insns {addr: insn}, jump tables)."""
    insns, owner, jumptables = {}, {}, {}
    seeds = [img.entry] + [a for a in img.exports if img.in_text(a)]
    # relocated dwords outside .text that point into .text: function pointers in data
    for r in img.relocs:
        if not img.in_text(r):
            t = img.dword(r)
            if img.in_text(t):
                seeds.append(t)
    funcs = {}
    work = list(dict.fromkeys(seeds))
    known = set(work)
    while True:
        _descend(img, work, known, funcs, insns, jumptables)
        # code addresses used as immediates (push offset ThreadProc, mov eax, offset
        # DlgProc, ...): the operand is relocated and points into .text
        more = []
        for a, i in insns.items():
            for op in i.operands:
                if op.type == X.X86_OP_IMM and img.in_text(op.imm & 0xffffffff) \
                        and i.mnemonic != 'call' and not i.mnemonic.startswith('j') \
                        and any(r in img.relocs for r in range(a, a + i.size)):
                    t = op.imm & 0xffffffff
                    if t not in known:
                        known.add(t)
                        more.append(t)
        if not more:
            return funcs, insns, jumptables
        work = more


def _descend(img, work, known, funcs, insns, jumptables):
    while work:
        f = work.pop()
        body, todo = set(), [f]
        while todo:
            a = todo.pop()
            while a not in body and img.in_text(a):
                i = insns.get(a) or img.insn(a)
                if i is None:
                    break
                insns[a] = i
                body.add(a)
                m, ops = i.mnemonic, i.operands
                nxt = a + i.size
                if m == 'call':
                    if ops[0].type == X.X86_OP_IMM and img.in_text(ops[0].imm) and ops[0].imm not in known:
                        known.add(ops[0].imm)
                        work.append(ops[0].imm)
                elif m == 'jmp' or m.startswith('j') or m.startswith('loop'):
                    op = ops[0]
                    if op.type == X.X86_OP_IMM:
                        todo.append(op.imm)
                    elif op.type == X.X86_OP_MEM and op.mem.base == 0 and op.mem.scale == 4 and op.mem.disp:
                        # switch: jmp [reg*4 + table]; entries are relocated .text addresses
                        tbl, cases = op.mem.disp, []
                        p = tbl
                        while p in img.relocs and img.in_text(img.dword(p)):
                            cases.append(img.dword(p))
                            p += 4
                        jumptables[a] = (tbl, cases)
                        todo.extend(cases)
                    if m == 'jmp':
                        # tail jump to another known function / import thunk ends the path
                        break
                if m in ('ret', 'retf', 'hlt') or (m == 'int3'):
                    break
                if m == 'call' and ops[0].type == X.X86_OP_MEM and \
                        img.imports.get(ops[0].mem.disp) in ('ExitProcess', 'ExitThread', 'RtlUnwind_'):
                    break
                a = nxt
        funcs[f] = body


def describe(img, funcs, insns):
    """Per function: callees, imports, strings, data refs; plus caller map."""
    info, callers = {}, collections.defaultdict(set)
    for f, body in funcs.items():
        calls, imps, strs, data = set(), set(), [], set()
        for a in sorted(body):
            i = insns[a]
            for op in i.operands:
                val = op.imm if op.type == X.X86_OP_IMM else op.mem.disp if op.type == X.X86_OP_MEM else None
                if val is None:
                    continue
                val &= 0xffffffff
                if i.mnemonic == 'call' and op.type == X.X86_OP_IMM and val in funcs:
                    calls.add(val)
                    callers[val].add(f)
                elif val in img.imports:
                    imps.add(img.imports[val])
                else:
                    s = img.string_at(val)
                    if s and s not in strs:
                        strs.append(s)
                    elif img.base + 0x15000 <= val < img.base + 0x1e000:
                        data.add(val)
        info[f] = dict(size=max(body) - f + insns[max(body)].size, calls=calls, imports=imps,
                       strings=strs, data=data)
    return info, callers


def main():
    src, outdir = sys.argv[1:3]
    img = Image(src)
    funcs, insns, jt = analyse(img)
    info, callers = describe(img, funcs, insns)
    os.makedirs(os.path.join(outdir, 'asm'), exist_ok=True)
    names = dict(img.exports)
    names[img.entry] = names.get(img.entry, '_DllMainCRTStartup')
    covered = set().union(*funcs.values())
    with open(os.path.join(outdir, 'functions.txt'), 'w') as out:
        out.write(f'# {len(funcs)} functions, {len(covered)} instructions, '
                  f'{sum(insns[a].size for a in covered)} of {img.t1 - img.t0} .text bytes reached\n')
        for f in sorted(funcs):
            d = info[f]
            out.write(f'{f:08x} {d["size"]:6d} {names.get(f, "sub_%08x" % f):24s} '
                      f'callers={len(callers[f]):2d} calls={",".join("%x" % c for c in sorted(d["calls"]))} '
                      f'imports={",".join(sorted(d["imports"]))} '
                      f'strings={" | ".join(s[:40] for s in d["strings"][:4])!r}\n')
    for f, body in funcs.items():
        with open(os.path.join(outdir, 'asm', f'{f:08x}.asm'), 'w') as out:
            out.write(f'; {names.get(f, "sub_%08x" % f)}  callers: '
                      + ' '.join('%x' % c for c in sorted(callers[f])) + '\n')
            for a in sorted(body):
                i = insns[a]
                note = ''
                for op in i.operands:
                    v = (op.imm if op.type == X.X86_OP_IMM else op.mem.disp if op.type == X.X86_OP_MEM else 0) & 0xffffffff
                    if v in img.imports:
                        note = img.imports[v]
                    elif v in names:
                        note = names[v]
                    elif v in funcs:
                        note = 'sub_%08x' % v
                    elif img.string_at(v):
                        note = repr(img.string_at(v)[:60])
                if a in jt:
                    note += f' ; switch table {jt[a][0]:x}: ' + ' '.join('%x' % c for c in jt[a][1])
                out.write(f'{a:08x}  {i.mnemonic:7s} {i.op_str:44s}{" ; " + note if note else ""}\n')
    gaps = []
    a = img.t0
    for b in sorted(covered):
        if b > a + 16:
            gaps.append((a, b))
        a = max(a, b + insns[b].size)
    print(f'{len(funcs)} functions; {sum(insns[a].size for a in covered)} / {img.t1 - img.t0} .text bytes reached; '
          f'{len(jt)} switch tables; {len(gaps)} unreached gaps > 16 bytes')
    for g in gaps[:40]:
        print(f'  gap {g[0]:08x}-{g[1]:08x} ({g[1] - g[0]} bytes)')


if __name__ == '__main__':
    main()
