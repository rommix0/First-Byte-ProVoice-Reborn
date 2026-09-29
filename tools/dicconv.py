"""Convert a 16-bit First Byte ProVoice / Monologue dictionary (*.DIC: kernel
dictionaries such as EWNBKERN.DIC and user/default dictionaries such as
FBV_EN.DIC) into the 32-bit format read by the 32-bit engine (FBVTV32.DLL).

Both versions share one layout; only the index differs:

  u16 count
  u16 format     16-bit: stale (often the pool size, sometimes garbage)
                 32-bit: 0x8000.  FBVTV32.DLL refuses a kernel or DictAdd
                 dictionary without this bit (E_DICT_OPEN, -109).
  count x 10-byte entries:
      u16 flags                 copied unchanged
      16-bit: far ptr word, far ptr phonetics  (segment:offset left over from
              the 16-bit engine's memory; the 16-bit loader re-derives them)
      32-bit: u32 word, u32 phonetics  (byte offsets into the string pool)
  string pool: word\\0 phonetics\\0, in entry order

The 32-bit engine memory-maps the file and uses the offsets as they are, so
they are rebuilt by walking the pool.  The pool itself is copied byte for
byte; flags and the entry order (sorted, which DictFind relies on) are kept.

Validated byte-exact against the shipped pairs EWNBKERN/ENNBKERN,
BW_BKERN/BNNBKERN, fbv_fr/FBVN_FR, FBV_SP/FBVN_SP and FBVW_BR/FBVN_BR.

Usage:
  python dicconv.py IN_16BIT.DIC OUT_32BIT.DIC [--ref REF_32BIT.DIC]
"""
import argparse
import struct
import sys

FORMAT_32 = 0x8000


def parse(d, path='dictionary'):
    """Return (count, format word, [flags], [(word, phonetics)]) of either version."""
    n, fmt = struct.unpack_from('<HH', d, 0)
    pool = d[4 + 10 * n:]
    strings = pool.split(b'\0')
    if strings[-1] != b'' or len(strings) - 1 != 2 * n:
        raise ValueError(f'{path}: {n} entries but {len(strings) - 1} pool strings')
    flags = [struct.unpack_from('<H', d, 4 + 10 * i)[0] for i in range(n)]
    return n, fmt, flags, list(zip(strings[0:-1:2], strings[1:-1:2]))


def convert(d, path='dictionary'):
    n, fmt, flags, entries = parse(d, path)
    out, pool, off = [struct.pack('<HH', n, FORMAT_32)], [], 0
    for fl, (word, phon) in zip(flags, entries):
        out.append(struct.pack('<HII', fl, off, off + len(word) + 1))
        off += len(word) + len(phon) + 2
        pool += [word, b'\0', phon, b'\0']
    new = b''.join(out + pool)
    assert len(new) == len(d) and new[4 + 10 * n:] == d[4 + 10 * n:]
    return new


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('src')
    ap.add_argument('dst')
    ap.add_argument('--ref', help='shipped 32-bit dictionary to compare against')
    a = ap.parse_args()
    d = open(a.src, 'rb').read()
    n, fmt, _, _ = parse(d, a.src)
    if fmt & FORMAT_32:
        print(f'{a.src}: already 32-bit (format word {fmt:#06x}); copying unchanged')
        new = d
    else:
        new = convert(d, a.src)
    open(a.dst, 'wb').write(new)
    print(f'{a.src} -> {a.dst}: {n} entries, {len(new)} bytes')
    if a.ref:
        ref = open(a.ref, 'rb').read()
        if new == ref:
            print(f'  identical to {a.ref}')
        else:
            rn, _, rflags, rent = parse(ref, a.ref)
            _, _, flags, ent = parse(new)
            words = {w: p for w, p in ent}
            diff = [(w, words.get(w), p) for w, p in rent if words.get(w) != p]
            print(f'  differs from {a.ref}: {n} vs {rn} entries, '
                  f'{len(diff)} pronunciations differ, flags differ: {flags != rflags}')
            for w, mine, theirs in diff[:10]:
                print(f'    {w.decode("latin-1")}: {mine!r} vs {theirs!r}')
            sys.exit(1)


if __name__ == '__main__':
    main()
