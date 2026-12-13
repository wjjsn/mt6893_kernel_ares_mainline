#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Read OS1 sparse super's vendor_a ext4 extents in place. No mount or unpack."""
import bisect, re, struct, sys
from pathlib import Path

f = Path(sys.argv[1]).open('rb')
dest = Path(sys.argv[2]) if len(sys.argv) > 2 else None
if dest:
    dest.mkdir(parents=True, exist_ok=True)
    wanted = set(sys.argv[3:])
    if not wanted or any(Path(n).name != n or n in ('', '.', '..') for n in wanted):
        sys.exit('expected firmware basenames')
magic, major, _, hdr, ch, block, total, count, _ = struct.unpack('<I4H4I', f.read(28))
assert magic == 0xed26ff3a and major == 1 and ch == 12
f.seek(hdr)
chunks, pos = {}, 0
for _ in range(count):
    kind, _, n, size = struct.unpack('<HHII', f.read(ch))
    if n:
        chunks[pos] = kind, f.tell(), n * block
    pos += n * block
    f.seek(size - ch, 1)
keys = sorted(chunks)

def read(off, size):
    out = bytearray()
    while size:
        base = keys[bisect.bisect_right(keys, off)-1]
        kind, src, length = chunks[base]
        n = min(base + length - off, size)
        assert n > 0
        if kind == 0xcac1:
            f.seek(src + off - base)
            out.extend(f.read(n))
        elif kind == 0xcac2:
            f.seek(src)
            shift = (off-base) % 4
            out.extend((f.read(4)*(n//4+2))[shift:shift+n])
        else:
            assert kind == 0xcac3
            out.extend(bytes(n))
        off += n
        size -= n
    return out

def num(buf, off, n=4):
    return int.from_bytes(buf[off:off+n], 'little')

h = read(12288, 65536)
assert h[:4] == b'0PLA'
start = num(h, 8)
for i in range(num(h, 84)):
    p = start + num(h, 80) + i*num(h, 88)
    if h[p:p+9] == b'vendor_a\0':
        e = start + num(h, 92) + num(h, p+40)*num(h, 100)
        assert num(h, p+44) == 1 and num(h, e+8) == 0
        vendor = num(h, e+12, 8)*512
        break
sb = read(vendor+1024, 1024)
assert num(sb, 56, 2) == 0xef53
bs = 1024 << num(sb, 24)
isz = num(sb, 88, 2)

def extents(b):
    assert num(b, 0, 2) == 0xf30a and num(b, 6, 2) <= 5
    for i in range(12, 12+12*num(b, 2, 2), 12):
        if num(b, 6, 2):
            yield from extents(read(vendor+bs*num(b, i+4, 6), bs))
        else:
            yield num(b, i), num(b, i+4, 2), num(b, i+8) + (num(b, i+6, 2)<<32)

def walk(ino, path):
    group, idx = divmod(ino-1, num(sb, 40))
    desc = read(vendor+bs+group*max(32, num(sb, 254, 2)), 32)
    inode = read(vendor+bs*num(desc, 8)+idx*isz, isz)
    length = num(inode, 4)
    assert length < 16*1024*1024
    data = bytearray(length)
    for logical, n, phys in extents(inode[40:100]):
        size = min(n*bs, length-logical*bs)
        data[logical*bs:logical*bs+size] = read(vendor+phys*bs, size)
    if num(inode, 0, 2) >> 12 != 4:
        if dest:
            name = Path(path).name
            (dest/name).write_bytes(data)
            wanted.remove(name)
            return
        for line in data.decode(errors='replace').splitlines():
            if re.search('gyro|baro|pressure|bmi|lsm6|icm4|bmp[23]|mt66|wlan|cs35|ov64|imx355',line,re.I):
                print(path, line[:180])
        return
    i = 0
    while i+8 <= length:
        child, step, length_name, mode = struct.unpack_from('<IHBB', data, i)
        name = data[i+8:i+8+length_name].decode(errors='replace')
        assert step >= 8
        i += step
        if not child or name in ('.','..'): continue
        loc = path+'/'+name
        if dest:
            if (mode == 2 and loc == '/firmware') or (mode == 1 and path == '/firmware' and name in wanted):
                walk(child, loc)
            continue
        print(loc)
        if mode == 2 or (mode == 1 and re.search(r'(sensor.*\.(json|xml|conf)|build.prop|WIFI.cfg)$',name,re.I)):
            walk(child, loc)

walk(2, '')
if dest and wanted:
    sys.exit('missing firmware: '+', '.join(sorted(wanted)))
