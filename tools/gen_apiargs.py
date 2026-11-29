# Build tools/apiargs.json.gz from Wine's .spec files: for every 32-bit Windows export, how many bytes of arguments it
# takes off the stack (stdcall/thiscall) or 0 (cdecl/varargs). The runtime uses it to give a function DAISY does not
# have yet a stub that returns 0 and keeps the stack right, instead of stopping the program.
# usage: python3 tools/gen_apiargs.py <wine source>/dlls
import gzip, json, os, re, sys
SIZE = {'int64': 8, 'double': 8, 'int128': 16}
LINE = re.compile(r'^\s*(?:\d+|@)\s+(stdcall|cdecl|varargs|thiscall|fastcall)\s+((?:-\S+\s+)*)([A-Za-z_?@$][^\s(]*)\s*\(([^)]*)\)')
out = {}
root = sys.argv[1]
for d in sorted(os.listdir(root)):
    p = os.path.join(root, d, d + '.spec')
    if not os.path.exists(p): continue
    t = {}
    for line in open(p, encoding='latin1'):
        m = LINE.match(line)
        if not m: continue
        conv, flags, name, args = m.groups()
        arch = re.search(r'-arch=(\S+)', flags)
        if arch and not any(a in ('win32', 'i386') for a in arch.group(1).split(',')) and not arch.group(1).startswith('!'): continue
        if arch and arch.group(1).startswith('!') and any(a in ('win32', 'i386') for a in arch.group(1)[1:].split(',')): continue
        if '-norelay' in flags and False: pass
        n = sum(SIZE.get(a, 4) for a in args.split())
        if conv == 'thiscall': n = max(0, n - 4)
        if conv in ('cdecl', 'varargs'): n = 0
        if conv == 'fastcall': n = max(0, n - 8)
        t[name] = n
    if t: out[d.lower()] = t
with gzip.open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'apiargs.json.gz'), 'wt') as f: json.dump(out, f, separators=(',', ':'), sort_keys=True)
print(len(out), 'libraries,', sum(len(v) for v in out.values()), 'functions')
