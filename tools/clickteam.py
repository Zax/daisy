"""A Clickteam Fusion game keeps its runtime (mmfs2.dll) and its extensions (.mfx, which are DLLs) packed after its
program, and writes them to a temporary folder when it starts, then loads them. DAISY rewrites code before it runs,
so those libraries are taken out here, at conversion, and rewritten with the game like any other library.

    clickteam.py <game.exe> <folder>   writes the packed files into <folder> and lists them in <folder>/.daisy-packed

The pack (measured on a Fusion 2.5 game, format 3): 8-byte magic, u32 header size (32), u32 pack size, u32 format,
two zero u32s, u32 count; each file is u16 name length, the name (UTF-16 in Unicode builds, else ANSI), a u32 in
newer builds, u32 size, then the data, zlib-compressed in newer builds."""
import os, struct, sys, zlib

MAGIC = b'\x77\x77\x77\x77\x49\x87\x47\x12'


def pe_end(b):
    o = struct.unpack_from('<I', b, 60)[0]; n = struct.unpack_from('<H', b, o + 6)[0]; opt = struct.unpack_from('<H', b, o + 20)[0]
    return max(sum(struct.unpack_from('<II', b, o + 24 + opt + 40 * i + 16)) for i in range(n))


def parse(b, start, count, wide, extra):
    """the files, or None when this layout does not fit (a name that is not a plain file name, a size past the end)"""
    p, out = start, []
    for _ in range(count):
        if p + 2 > len(b): return None
        n = struct.unpack_from('<H', b, p)[0]; p += 2; k = n * (2 if wide else 1)
        if not 0 < n < 260 or p + k > len(b): return None
        try: name = b[p:p + k].decode('utf-16-le' if wide else 'latin-1')
        except UnicodeDecodeError: return None
        if any(c in name for c in '\0/\\:') or name.startswith('.'): return None
        p += k + (4 if extra else 0)
        if p + 4 > len(b): return None
        s = struct.unpack_from('<I', b, p)[0]; p += 4
        if p + s > len(b): return None
        out.append((name, b[p:p + s])); p += s
    return out


def files(exe):
    with open(exe, 'rb') as f: b = f.read()
    try: i = pe_end(b)
    except (struct.error, ValueError): return []
    if b[i:i + 8] != MAGIC: return []
    count = struct.unpack_from('<I', b, i + 28)[0]
    if not 0 < count < 4096: return []
    for wide in (True, False):
        for extra in (True, False):
            r = parse(b, i + 32, count, wide, extra)
            if r: break
        if r: break
    else: return []
    out = []
    for name, data in r:
        if data[:1] == b'\x78':
            try: data = zlib.decompress(data)
            except zlib.error: pass
        out.append((name, data))
    return out


def main():
    exe, dest = sys.argv[1], sys.argv[2]
    got = files(exe)
    names = []
    for name, data in got:
        p = os.path.join(dest, name)
        if os.path.exists(p): continue          # a copy shipped beside the program wins
        with open(p + '.t', 'wb') as f: f.write(data)
        os.replace(p + '.t', p); names.append(name)
    if names:
        with open(os.path.join(dest, '.daisy-packed'), 'w') as f: f.write('\n'.join(names) + '\n')
    print(f'clickteam: {len(names)} packed file(s) taken out of {os.path.basename(exe)}' if got else 'clickteam: no packed files')


if __name__ == '__main__':
    main()
