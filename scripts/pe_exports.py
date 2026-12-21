#!/usr/bin/env python3
"""从 PE dll 提取导出符号名，写出供 dlltool 使用的 .def（跳过 C++ 修饰名）。"""
import struct, sys

def main(path, out):
    d = open(path, 'rb').read()
    pe = struct.unpack_from('<I', d, 0x3c)[0]
    nsec = struct.unpack_from('<H', d, pe + 6)[0]
    optsz = struct.unpack_from('<H', d, pe + 20)[0]
    opt = pe + 24
    magic = struct.unpack_from('<H', d, opt)[0]
    dd = opt + (112 if magic == 0x20b else 96)
    exp_rva = struct.unpack_from('<I', d, dd)[0]
    secs = []
    for i in range(nsec):
        b = opt + optsz + i * 40
        vs = struct.unpack_from('<I', d, b + 8)[0]
        va = struct.unpack_from('<I', d, b + 12)[0]
        raw = struct.unpack_from('<I', d, b + 20)[0]
        secs.append((va, vs, raw))
    def r2o(rva):
        for va, vs, raw in secs:
            if va <= rva < va + max(vs, 1) + 0x10000:
                return raw + (rva - va)
        return None
    eo = r2o(exp_rva)
    nname = struct.unpack_from('<I', d, eo + 24)[0]
    anames = struct.unpack_from('<I', d, eo + 32)[0]
    ao = r2o(anames)
    names = []
    for i in range(nname):
        o = r2o(struct.unpack_from('<I', d, ao + i * 4)[0])
        e = d.index(b'\0', o)
        n = d[o:e].decode('latin-1')
        if not n.startswith('?'):
            names.append(n)
    with open(out, 'w') as f:
        f.write('LIBRARY obs.dll\nEXPORTS\n')
        for n in names:
            f.write('  ' + n + '\n')
    print('exports:', len(names))

if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
