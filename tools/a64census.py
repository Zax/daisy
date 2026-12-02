# a64census.py <file or dir>...: every x86-64 instruction the arm64 lifter has no handler for, across all 64-bit PE
# files given (programs and their DLLs), with how many places use it and which files. Run before a test round so
# the whole gap is fixed in one batch instead of one stop per run.
import os, sys, struct, collections
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from pe2mac import lift_a64 as L


def pe64(p):
    try:
        with open(p, 'rb') as f: b = f.read(4096)
        if b[:2] != b'MZ': return False
        o = struct.unpack_from('<I', b, 0x3c)[0]
        return b[o:o + 4] == b'PE\0\0' and struct.unpack_from('<H', b, o + 24)[0] == 0x20b
    except Exception: return False


def files(args):
    for a in args:
        if os.path.isdir(a):
            for d, _, fs in os.walk(a):
                for f in fs:
                    if f.lower().endswith(('.exe', '.dll', '.pyd')) and pe64(os.path.join(d, f)): yield os.path.join(d, f)
        elif pe64(a): yield a


def main():
    miss = collections.defaultdict(lambda: [0, set()]); seen = set(); nf = 0; LF = object.__new__(L.Lifter)
    for p in files(sys.argv[1:]):
        k = os.path.basename(p).lower()
        if k in seen: continue
        seen.add(k); nf += 1
        try:
            rw = L.Disc64(p); rw.discover()
        except Exception as e:
            print(f'  {k}: could not read ({e})', file=sys.stderr); continue
        for i in rw.insns.values():
            m = i.mnemonic
            for pre in ('xacquire ', 'xrelease ', 'lock ', 'rep ', 'repe ', 'repne ', 'notrack ', 'bnd '):
                if m.startswith(pre): m = m[len(pre):]
            fm = L.flow_mn(m)
            if fm in L.JCC or fm in L.LOOPS or fm in ('jmp', 'call', 'ret', 'jecxz', 'jrcxz'): continue
            if getattr(LF, 'i_' + m.replace(' ', '_'), None) is None:   # an instance: some handlers come from __getattr__
                e = miss[m]; e[0] += 1; e[1].add(k)
    print(f'{nf} files')
    for m, (n, fs) in sorted(miss.items(), key=lambda kv: -kv[1][0]):
        print(f'{m:16} {n:7}  {len(fs)} files: ' + ' '.join(sorted(fs)[:6]))


if __name__ == '__main__':
    main()
