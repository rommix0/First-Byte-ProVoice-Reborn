"""Convert a 16-bit (NE) First Byte ProVoice speech-font DLL into the 32-bit (PE)
resource-only format used by the 32-bit Monologue engine.

Speech-font DLLs carry no voice logic: the NE files hold a stock 1.5 KB
LibEntry/WEP stub, the PE files hold no code at all.  Conversion is a pure
resource re-packing, derived by diffing matched W/N pairs (EAW_1K8/EAN_1K8,
EAW_2K6/EAN_2K6, BBW_1K8/BBN_1K8, ESWB1K8/ESNB1K8, ESWA2K6/ESNA2K6):

  RULE          byte-identical; true length = 10 + sum(header words 1..3),
                except RULE 354: one u16 per rule pass (NUMRULEPASSES)
  PCMD 500..N   16 KB chunks (64 KB segment limit) -> one blob, PCMD 500;
                a waveform of length n (INST field 1; bytes of decoded PCM)
                occupies n bytes, or n//2 + 1 in "D" (delta-compressed) fonts
  DELTA_TABLE   byte-identical.  Present when SPEECH_HDR field 0 has bit 0x4.
                the engine decodes first-order DPCM (s += table[code]):
                16-bit fonts: int16 start sample, then one 8-bit code per
                sample into 256 x int16; 8-bit fonts: u8 start sample, then
                two 4-bit codes per byte into a byte table (US 4,617,645)
  INST 400..N   records u16 {flags, len, chunk, offset, len2}
                -> one resource of u32 {flags, len, linear offset, len2}
  DEMI          left+right demi-diphone tables, 2*P*P u16 -> u32 (P = phonemes)
  SPEECH_HDR    6 u16 + 1 u8 -> 7 u32, then the phoneme symbol list verbatim
  MOUTH_SHAPES  3 bytes per phoneme + 3-byte terminator
  KERNEL_DIC    kernel dictionary file name, 16-bit "xW?" -> 32-bit "xNN"
  RCDATA        int16 tuning values -> int32; NUM*RESOURCES -> 1 (u16)
  STRINGTABLE   ANSI Pascal strings -> UTF-16 Pascal strings
  VERSIONINFO   dropped (32-bit fonts ship without it)

Background: US 4,692,941 (segment lists / phoneme-and-transition tables),
US 4,833,718 and 4,852,168 (instruction lists, demi-diphones, delta tables).

Usage:
  python fbvconv.py IN_16BIT.DLL OUT_32BIT.DLL [--dict NAME] [--ref REF_32BIT.DLL]
"""
import argparse
import struct
import sys

LANG_EN_US = 0x409
RT_STRING, RT_RCDATA, RT_VERSION = 6, 10, 16
INST_REC16, INST_REC32 = 10, 16


# ---------------------------------------------------------------- readers

def read_ne_resources(path):
    """Return {(type, id): bytes} for an NE module.  Types/ids are ints or str.
    Data includes the alignment padding NE stores after every resource."""
    d = open(path, 'rb').read()
    lfa = struct.unpack_from('<I', d, 0x3c)[0]
    if d[lfa:lfa + 2] != b'NE':
        raise ValueError(f'{path}: not an NE (16-bit) module')
    rt = lfa + struct.unpack_from('<H', d, lfa + 0x24)[0]
    shift = struct.unpack_from('<H', d, rt)[0]

    def name(v):
        if v & 0x8000:
            return v & 0x7fff
        return d[rt + v + 1:rt + v + 1 + d[rt + v]].decode('latin-1')

    out, p = {}, rt + 2
    while True:
        tid, cnt = struct.unpack_from('<HH', d, p)
        if tid == 0:
            return out
        p += 8
        for _ in range(cnt):
            off, ln, _, rid = struct.unpack_from('<HHHH', d, p)
            out[(name(tid), name(rid))] = d[off << shift:(off + ln) << shift]
            p += 12


def read_pe_resources(path):
    """Return {(type, id): bytes} for a PE module (first language only)."""
    d = open(path, 'rb').read()
    lfa = struct.unpack_from('<I', d, 0x3c)[0]
    if d[lfa:lfa + 2] != b'PE':
        raise ValueError(f'{path}: not a PE module')
    ns, so = struct.unpack_from('<H', d, lfa + 6)[0], struct.unpack_from('<H', d, lfa + 20)[0]
    rva = struct.unpack_from('<I', d, lfa + 24 + 96 + 8 * 2)[0]
    secs = [struct.unpack_from('<IIII', d, lfa + 24 + so + 40 * i + 8) for i in range(ns)]

    def v2o(v):
        for vs, va, rs, rp in secs:
            if va <= v < va + max(vs, rs):
                return v - va + rp
    base = v2o(rva)

    def name(e):
        if e & 0x80000000:
            o = base + (e & 0x7fffffff)
            return d[o + 2:o + 2 + 2 * struct.unpack_from('<H', d, o)[0]].decode('utf-16le')
        return e

    out = {}

    def walk(off, path):
        nn, ni = struct.unpack_from('<HH', d, base + off + 12)
        for i in range(nn + ni):
            e, x = struct.unpack_from('<II', d, base + off + 16 + 8 * i)
            if x & 0x80000000:
                walk(x & 0x7fffffff, path + [name(e)])
            elif (path[0], path[1]) not in out:
                dva, dsz = struct.unpack_from('<II', d, base + x)
                out[(path[0], path[1])] = d[v2o(dva):v2o(dva) + dsz]
    walk(0, [])
    return out


# ---------------------------------------------------------------- conversion

def series(res, rtype, first):
    """Consecutive resources rtype first, first+1, ... in order."""
    out, i = [], first
    while (rtype, i) in res:
        out.append(res[(rtype, i)])
        i += 1
    return out


def convert(ne, dict_name=None, log=print):
    out = {}

    # SPEECH_HDR: u16 x6 (?, phonemes, rate, bits, pitch period, ?), u8, symbol list
    hdr = ne[('SPEECH_HDR', 256)]
    fields = struct.unpack_from('<6H', hdr) + (hdr[12],)
    nphon = fields[1]
    symbols = hdr[13:hdr.index(b'\0', 13) + 1]
    out[('SPEECH_HDR', 256)] = struct.pack('<7I', *fields) + symbols
    log(f'  SPEECH_HDR: {nphon} phonemes, {fields[2]} Hz, {fields[3]}-bit')

    # "D" (compressed) fonts store a start sample plus one delta code per
    # remaining sample (half the decoded size + 1); plain fonts store raw PCM.
    delta = any(k[0] == 'DELTA_TABLE' for k in ne)
    if delta:
        def stored_size(n): return (n + 1) // 2 + 1
    else:
        def stored_size(n): return n

    # INST: every resource but the last holds a whole number of records;
    # the last is zero-padded, so trailing all-zero records are padding.
    inst = series(ne, 'INST', 400)
    recs = []
    for i, r in enumerate(inst):
        n = len(r) // INST_REC16
        recs += [struct.unpack_from('<5H', r, INST_REC16 * j) for j in range(n)]
    while recs and not any(recs[-1]):
        recs.pop()

    # PCMD: a chunk's real length is the furthest byte any record reaches in it.
    # Only `ln` is stored; `ln2` can exceed it (played length, zero-extended).
    chunks = series(ne, 'PCMD', 500)
    used = [0] * len(chunks)
    for flags, ln, chunk, off, ln2 in recs:
        used[chunk] = max(used[chunk], off + stored_size(ln))
    for i, (c, u) in enumerate(zip(chunks, used)):
        if any(c[u:]):
            log(f'  warning: PCMD {500 + i} has non-zero data past computed end {u}')
    start = [0]
    for u in used:
        start.append(start[-1] + u)
    out[('PCMD', 500)] = b''.join(c[:u] for c, u in zip(chunks, used))
    out[('INST', 400)] = b''.join(struct.pack('<4I', f, l, start[c] + o, l2)
                                  for f, l, c, o, l2 in recs)
    log(f'  INST: {len(inst)} resources -> {len(recs)} records;  '
        f'PCMD: {len(chunks)} chunks -> {start[-1]} bytes{" (delta-compressed)" if delta else ""}')

    # DEMI: left and right demi-diphone tables, P x P each
    n = 2 * nphon * nphon
    out[('DEMI', 258)] = struct.pack(f'<{n}I', *struct.unpack_from(f'<{n}H', ne[('DEMI', 258)]))

    passes = struct.unpack_from('<h', ne[(RT_RCDATA, 'NUMRULEPASSES')])[0]
    for k, v in ne.items():
        if k == ('RULE', 354):                  # one u16 per rule pass, not a rule program
            out[k] = v[:2 * passes]
        elif k[0] == 'RULE':
            w = struct.unpack_from('<4H', v)
            out[k] = v[:10 + w[1] + w[2] + w[3]]
        elif k[0] == 'MOUTH_SHAPES':
            out[k] = v[:3 * nphon].ljust(3 * nphon + 3, b'\0')
        elif k[0] == 'KERNEL_DIC':
            old = v[:v.index(b'\0')].decode('latin-1')
            new = old[0] + 'NN' + old[3:]
            out[k] = new.encode('latin-1') + b'\0'
            log(f'  KERNEL_DIC: {old} -> {new} (32-bit dictionary file must exist beside the font)')
        elif k[0] == RT_RCDATA:
            if k[1] in ('NUMINSTRESOURCES', 'NUMPCMRESOURCES'):
                out[k] = struct.pack('<H', 1)
            elif k[1] == 'VERSIONNUMBER':
                out[k] = v.rstrip(b'\0')
            else:
                out[k] = struct.pack('<i', struct.unpack_from('<h', v)[0])
        elif k[0] == RT_STRING:
            out[k] = convert_string_block(v, dict_name, log)
        elif k[0] == 'DELTA_TABLE':
            out[k] = v
        elif k[0] in ('SPEECH_HDR', 'INST', 'PCMD', 'DEMI', RT_VERSION):
            pass
        else:
            log(f'  warning: unknown resource {k} copied verbatim')
            out[k] = v
    return out


def convert_string_block(v, dict_name, log):
    """16 ANSI length-prefixed strings -> 16 UTF-16 length-prefixed strings."""
    strings, p = [], 0
    for _ in range(16):
        n = v[p]
        strings.append(v[p + 1:p + 1 + n].decode('latin-1'))
        p += 1 + n
    for i, s in enumerate(strings):
        if dict_name and s.upper().endswith('.DIC'):
            log(f'  default dictionary: {s} -> {dict_name}')
            strings[i] = dict_name
    return b''.join(struct.pack('<H', len(s)) + s.encode('utf-16le') for s in strings)


# ---------------------------------------------------------------- PE writer

def align(n, a):
    return (n + a - 1) // a * a


def build_rsrc(res, rva):
    """Serialize a type/name/language resource tree placed at section RVA `rva`."""
    def key(k):  # named entries first (case-insensitive order), then ids ascending
        return (0, k.upper(), '') if isinstance(k, str) else (1, '', k)

    tree = {}
    for (t, i), v in res.items():
        tree.setdefault(t, {})[i] = v
    types = sorted(tree, key=key)

    ndirs = 1 + len(types) + sum(len(tree[t]) for t in types)
    nentries = len(types) + 2 * sum(len(tree[t]) for t in types)
    dir_size = 16 * ndirs + 8 * nentries
    names = sorted({n for t in types for n in [t, *tree[t]] if isinstance(n, str)})
    name_off, p = {}, dir_size
    for n in names:
        name_off[n] = p
        p += 2 + 2 * len(n)
    leaves_off = align(p, 4)
    leaves = [(t, i) for t in types for i in sorted(tree[t], key=key)]
    data_off = align(leaves_off + 16 * len(leaves), 8)

    buf = bytearray(data_off)
    for n in names:
        struct.pack_into(f'<H{2 * len(n)}s', buf, name_off[n], len(n), n.encode('utf-16le'))

    def entry_id(n):
        return 0x80000000 | name_off[n] if isinstance(n, str) else n

    def dirhdr(off, items):
        nn = sum(isinstance(x, str) for x in items)
        struct.pack_into('<IIHHHH', buf, off, 0, 0, 0, 0, nn, len(items) - nn)

    # layout: root, then each type dir, then each name dir (1 language each)
    dirhdr(0, types)
    type_dir = {}
    p = 16 + 8 * len(types)
    for t in types:
        type_dir[t] = p
        p += 16 + 8 * len(tree[t])
    name_dir = {}
    for t, i in leaves:
        name_dir[(t, i)] = p
        p += 16 + 8
    for n, t in enumerate(types):
        struct.pack_into('<II', buf, 16 + 8 * n, entry_id(t), 0x80000000 | type_dir[t])
        ids = sorted(tree[t], key=key)
        dirhdr(type_dir[t], ids)
        for m, i in enumerate(ids):
            struct.pack_into('<II', buf, type_dir[t] + 16 + 8 * m,
                             entry_id(i), 0x80000000 | name_dir[(t, i)])
    for n, (t, i) in enumerate(leaves):
        dirhdr(name_dir[(t, i)], [LANG_EN_US])
        struct.pack_into('<II', buf, name_dir[(t, i)] + 16, LANG_EN_US, leaves_off + 16 * n)
        v = tree[t][i]
        struct.pack_into('<IIII', buf, leaves_off + 16 * n, rva + len(buf), len(v), 0, 0)
        buf += v
        buf += b'\0' * (align(len(buf), 8) - len(buf))
    return bytes(buf)


def write_pe(res, path):
    FILE_ALIGN, SECT_ALIGN = 0x200, 0x1000
    rsrc_rva = SECT_ALIGN
    rsrc = build_rsrc(res, rsrc_rva)
    reloc = struct.pack('<II', 0, 8)          # one empty block, as the originals carry
    reloc_rva = rsrc_rva + align(len(rsrc), SECT_ALIGN)
    image_size = reloc_rva + SECT_ALIGN
    rsrc_raw = FILE_ALIGN
    reloc_raw = rsrc_raw + align(len(rsrc), FILE_ALIGN)

    stub = bytes.fromhex('0e1fba0e00b409cd21b8014ccd21') + \
        b'This program cannot be run in DOS mode.\r\r\n$'
    lfanew = 0x80
    mz = bytearray(lfanew)
    struct.pack_into('<2sHHHHHHHHHHHHH', mz, 0, b'MZ', 0x90, 3, 0, 4, 0, 0xffff, 0,
                     0xb8, 0, 0, 0, 0x40, 0)
    struct.pack_into('<I', mz, 0x3c, lfanew)
    mz[0x40:0x40 + len(stub)] = stub

    fh = struct.pack('<4sHHIIIHH', b'PE\0\0', 0x14c, 2, 0, 0, 0, 224,
                     0x2106)  # DLL | 32BIT_MACHINE | LINE_NUMS_STRIPPED | EXECUTABLE
    dirs = [(0, 0)] * 16
    dirs[2] = (rsrc_rva, len(rsrc))
    dirs[5] = (reloc_rva, len(reloc))
    init_size = align(len(rsrc), FILE_ALIGN) + FILE_ALIGN
    opt = struct.pack('<HBBIIIIIIIIIHHHHHHIIIIHHIIIIII', 0x10b, 2, 0x37, 0, init_size, 0,
                      0, SECT_ALIGN, SECT_ALIGN, 0x10000000, SECT_ALIGN, FILE_ALIGN,
                      1, 0, 0, 0, 4, 0, 0, image_size, FILE_ALIGN, 0, 2, 0,
                      0x100000, 0x1000, 0x100000, 0x1000, 0, 16)
    opt += b''.join(struct.pack('<II', *x) for x in dirs)

    def sec(name, vsize, rva, rawsize, raw, chars):
        return struct.pack('<8sIIIIIIHHI', name, vsize, rva, rawsize, raw, 0, 0, 0, 0, chars)
    secs = sec(b'.rsrc', len(rsrc), rsrc_rva, align(len(rsrc), FILE_ALIGN), rsrc_raw, 0x40000040) + \
        sec(b'.reloc', len(reloc), reloc_rva, FILE_ALIGN, reloc_raw, 0x42000040)

    head = (bytes(mz) + fh + opt + secs).ljust(FILE_ALIGN, b'\0')
    with open(path, 'wb') as f:
        f.write(head + rsrc.ljust(align(len(rsrc), FILE_ALIGN), b'\0') +
                reloc.ljust(FILE_ALIGN, b'\0'))


# ---------------------------------------------------------------- verification

def compare(mine, ref, log=print):
    """Resource-by-resource comparison against a shipped 32-bit font."""
    diffs = 0
    for k in sorted(set(mine) | set(ref), key=str):
        a, b = mine.get(k), ref.get(k)
        if a == b:
            continue
        diffs += 1
        if a is None or b is None:
            log(f'  {k}: only in {"reference" if a is None else "converted"}')
        else:
            at = next((i for i in range(min(len(a), len(b))) if a[i] != b[i]), min(len(a), len(b)))
            log(f'  {k}: differs (len {len(a)} vs {len(b)}, first difference at byte {at}): '
                f'{a[at:at + 12].hex(" ")} | {b[at:at + 12].hex(" ")}')
    log(f'  {len(ref)} reference resources, {diffs} differ')
    return diffs


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('src', help='16-bit (NE) speech font DLL')
    ap.add_argument('dst', help='32-bit (PE) speech font DLL to write')
    ap.add_argument('--dict', help='default user dictionary file name to embed '
                                   '(32-bit fonts use e.g. FBVNTINY.DIC, FBVN_BR.DIC)')
    ap.add_argument('--ref', help='shipped 32-bit font to compare the result against')
    a = ap.parse_args()

    print(f'{a.src} -> {a.dst}')
    res = convert(read_ne_resources(a.src), a.dict)
    write_pe(res, a.dst)
    back = read_pe_resources(a.dst)
    assert back == res, 'PE round-trip mismatch'
    print(f'  wrote {len(res)} resources; re-read OK')
    if a.ref:
        print(f'compare with {a.ref}:')
        compare(back, read_pe_resources(a.ref))


if __name__ == '__main__':
    sys.exit(main())
