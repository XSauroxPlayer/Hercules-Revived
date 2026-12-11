"""InstallShield 3 .Z archives (DATA32.Z): table of contents and PKWARE DCL "implode" decompression.

    python tools/isz.py <archive.Z> [out_dir]     lists, or extracts to out_dir

The decompressor follows Mark Adler's blast.c (zlib/contrib/blast), with table lookups for speed.
"""
import struct
import sys
from pathlib import Path

MAXBITS = 13
# Compact code lengths (blast.c): each byte = (repeat - 1) << 4 | length.
LITLEN = bytes([11, 124, 8, 7, 28, 7, 188, 13, 76, 4, 10, 8, 12, 10, 12, 10, 8, 23, 8, 9, 7, 6, 7, 8, 7, 6, 55, 8,
                23, 24, 12, 11, 7, 9, 11, 12, 6, 7, 22, 5, 7, 24, 6, 11, 9, 6, 7, 22, 7, 11, 38, 7, 9, 8, 25, 11, 8,
                11, 9, 12, 8, 12, 5, 38, 5, 38, 5, 11, 7, 5, 6, 21, 6, 10, 53, 8, 7, 24, 10, 27, 44, 253, 253, 253,
                252, 252, 252, 13, 12, 45, 12, 45, 12, 61, 12, 45, 44, 173])
LENLEN = bytes([2, 35, 36, 53, 38, 23])
DISTLEN = bytes([2, 20, 53, 230, 247, 151, 248])
BASE = [3, 2, 4, 5, 6, 7, 8, 9, 10, 12, 16, 24, 40, 72, 136, 264]
EXTRA = [0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8]


def table(rep):
    """lookup table: the next MAXBITS input bits (LSB first) -> (symbol, code length)"""
    lengths = []
    for b in rep:
        lengths += [b & 15] * ((b >> 4) + 1)
    count = [0] * (MAXBITS + 1)
    for n in lengths:
        count[n] += 1
    offs = [0] * (MAXBITS + 2)
    for n in range(1, MAXBITS):
        offs[n + 1] = offs[n] + count[n]
    symbol = [0] * len(lengths)
    for s, n in enumerate(lengths):
        if n:
            symbol[offs[n]] = s
            offs[n] += 1
    out = []
    for v in range(1 << MAXBITS):  # blast.c decode(), run once per possible input
        code = first = index = 0
        for n in range(1, MAXBITS + 1):
            code |= (v >> (n - 1) & 1) ^ 1
            c = count[n]
            if code < first + c:
                out.append((symbol[index + code - first], n))
                break
            index += c
            first = (first + c) << 1
            code <<= 1
        else:
            out.append((None, MAXBITS))
    return out


LIT, LEN, DIST = table(LITLEN), table(LENLEN), table(DISTLEN)


def explode(src):
    """decompresses one PKWARE DCL stream"""
    coded, dictbits = src[0], src[1]
    if coded > 1 or not 4 <= dictbits <= 6:
        raise ValueError("not a DCL implode stream")
    out = bytearray()
    pos, buf, cnt = 2, 0, 0
    n = len(src)
    mask = (1 << MAXBITS) - 1
    while True:
        while cnt < 32 and pos < n:  # keep at least MAXBITS + 8 bits at hand
            buf |= src[pos] << cnt
            pos += 1
            cnt += 8
        if buf & 1:
            buf >>= 1
            sym, k = LEN[buf & mask]
            buf >>= k
            e = EXTRA[sym]
            length = BASE[sym] + (buf & ((1 << e) - 1))
            buf >>= e
            cnt -= 1 + k + e
            if length == 519:
                return bytes(out)
            while cnt < 32 and pos < n:
                buf |= src[pos] << cnt
                pos += 1
                cnt += 8
            s = 2 if length == 2 else dictbits
            sym, k = DIST[buf & mask]
            buf >>= k
            dist = (sym << s) + (buf & ((1 << s) - 1)) + 1
            buf >>= s
            cnt -= k + s
            if dist > len(out):
                raise ValueError("distance too far back")
            start = len(out) - dist
            if dist >= length:
                out += out[start:start + length]
            else:
                for i in range(length):
                    out.append(out[start + i])
        else:
            buf >>= 1
            if coded:
                sym, k = LIT[buf & mask]
            else:
                sym, k = buf & 255, 8
            out.append(sym)
            buf >>= k
            cnt -= 1 + k
        if cnt < 0:
            raise ValueError("input ended early")


def entries(data):
    """[(path, size, packed bytes)] of an InstallShield 3 archive"""
    if data[:4] != b"\x13\x5d\x65\x8c":
        raise ValueError("not an InstallShield 3 archive")
    nfiles = struct.unpack_from("<H", data, 0x0C)[0]
    toc = struct.unpack_from("<I", data, 0x29)[0]
    ndirs = struct.unpack_from("<H", data, 0x31)[0]
    pos, dirs = toc, []
    for _ in range(ndirs):
        _count, size, name_len = struct.unpack_from("<HHH", data, pos)
        dirs.append(data[pos + 6:pos + 6 + name_len].decode("latin-1"))
        pos += size
    out = []
    for _ in range(nfiles):
        d, size, packed, offset = struct.unpack_from("<HIII", data, pos + 1)
        entry_len = struct.unpack_from("<H", data, pos + 23)[0]
        name_len = data[pos + 29]
        name = data[pos + 30:pos + 30 + name_len].decode("latin-1")
        path = f"{dirs[d]}\\{name}" if dirs[d] else name
        out.append((path, size, data[offset:offset + packed]))
        pos += entry_len
    return out


def main():
    data = Path(sys.argv[1]).read_bytes()
    out = Path(sys.argv[2]) if len(sys.argv) > 2 else None
    for path, size, packed in entries(data):
        print(f"{size:10d} {len(packed):10d} {path}")
        if out:
            raw = explode(packed)
            if len(raw) != size:
                raise ValueError(f"{path}: {len(raw)} bytes, expected {size}")
            dst = out / path.replace("\\", "/")
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_bytes(raw)


if __name__ == "__main__":
    main()
