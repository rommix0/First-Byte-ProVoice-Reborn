"""Read access to the original FBVTV32.DLL image: sections, virtual-address
reads and base relocations.  Shared by the standalone-build generators."""
import struct

BASE = 0x10000000


class Image:
    def __init__(self, path):
        d = self.data = open(path, 'rb').read()
        pe = struct.unpack_from('<I', d, 0x3c)[0]
        n = struct.unpack_from('<H', d, pe + 6)[0]
        opt = struct.unpack_from('<H', d, pe + 20)[0]
        self.base = base = struct.unpack_from('<I', d, pe + 24 + 28)[0]
        self.sections = []
        for i in range(n):
            o = pe + 24 + opt + 40 * i
            name, vs, va, rs, ra = struct.unpack_from('<8sIIII', d, o)
            self.sections.append((name.rstrip(b'\0').decode(), base + va, vs, ra, rs))
        rva, size = struct.unpack_from('<II', d, pe + 24 + 96 + 5 * 8)
        self.relocs = set()
        p = self._off(base + rva) if rva else None
        end = p + size if p is not None else 0
        p = p or 0
        while p < end:
            page, sz = struct.unpack_from('<II', d, p)
            if not sz:
                break
            for i in range((sz - 8) // 2):
                e = struct.unpack_from('<H', d, p + 8 + 2 * i)[0]
                if e >> 12 == 3:
                    self.relocs.add(base + page + (e & 0xfff))
            p += sz

    def section_of(self, va):
        for s in self.sections:
            if s[1] <= va < s[1] + max(s[2], s[4]):
                return s
        return None

    def _off(self, va):
        s = self.section_of(va)
        if not s or va - s[1] >= s[4]:
            return None                     # outside the file: zero-filled
        return s[3] + va - s[1]

    def read(self, va, n):
        out = bytearray(n)
        for i in range(n):
            o = self._off(va + i)
            if o is not None:
                out[i] = self.data[o]
        return bytes(out)

    def dword(self, va):
        return struct.unpack('<I', self.read(va, 4))[0]

    def relocs_in(self, va, n):
        return sorted(r for r in self.relocs if va <= r < va + n)
