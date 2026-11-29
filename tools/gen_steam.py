"""gen_steam.py <lsteamclient folder> <daisy source root>: writes w64/steam_gen.h, DAISY's bridge from a Windows game's
Steam interfaces to the Steam client of the Mac (steamclient.dylib of Steam for Mac).

The input is Proton's lsteamclient (github.com/ValveSoftware/Proton, folder lsteamclient): its winISteam*.c list every
interface version's methods in Windows vtable order with their Windows prototypes and 32-bit stack sizes, and
unixlib_generated.cpp + steamclient_structs_generated.h give the callback structs whose layout differs between
Windows and the Mac, with the field copies that convert them.

For each method the output has a 64-bit thunk (a Microsoft x64 function with the Windows prototype, calling the Mac
object's method with the System V convention; the compiler converts the registers) and a 32-bit thunk (a DAISY
native reading the thiscall stack). The Mac object's method is found by vtable slot: the same order as Windows,
except that MSVC lists overloaded methods in reverse declaration order (GetStat_2 before GetStat), so each run of
overloads is reversed back.

A method whose arguments need a layout conversion this bridge does not do yet (callback objects the game passes in,
structs whose layout differs) is generated as "unsupported": it returns zero and says so once in the log."""
import os, re, sys

src, root = sys.argv[1], sys.argv[2]
_sh = open(os.path.join(src, 'steamclient_structs_generated.h')).read()
def zero_size(st, bits):
    """bytes a not-bridged method may zero in the game's result: the smallest layout Proton has for the type (the plain
    one and the w32_/w64_ ones). Writing more ran over the caller's frame: an 8-byte zero into a 2-byte
    InputDigitalActionData_t wiped the saved ebp beside it and the game crashed on its way out of the frame."""
    names = ([st] if re.search(r'\bstruct %s\b' % re.escape(st), _sh) else []) + \
        sorted(set(re.findall(r'\bstruct (w%d_%s(?:_\w+)?)\b' % (bits, re.escape(st)), _sh)))
    if not names: return '0'
    e = f'sizeof({names[0]})'
    for n in names[1:]: e = f'(sizeof({n}) < {e} ? sizeof({n}) : {e})'
    return e

PROTO = re.compile(r'^(.+?) __thiscall (winI\w+?)\((.*)\)$')
VT = re.compile(r'__ASM_VTABLE\((winI\w+),(.*?)\);?\s*\n\s*(?:__ASM|\))', re.S)


def parse_params(s):
    out = []
    if '(' in s: return [('struct w_iface *', '_this'), ('?', '_fnptr')]   # a function-pointer argument: not bridged
    for i, p in enumerate([x.strip() for x in s.split(',')]):
        m = re.match(r'^(.*?)(\w+)$', p)
        out.append((m.group(1).strip(), m.group(2)) if m and m.group(1).strip() else ('?', f'_a{i}'))
    return out


ifaces = []          # (version, [(method name, proto or None)])
protos = {}          # function name -> (ret, params, body, pop)
for f in sorted(os.listdir(src)):
    if not (f.startswith('winISteam') and f.endswith('.c')): continue
    text = open(os.path.join(src, f)).read()
    pops = dict((n, int(b)) for n, b in re.findall(r'DEFINE_THISCALL_WRAPPER\((\w+), (\d+)\)', text))
    lines = text.split('\n')
    for i, l in enumerate(lines):
        m = PROTO.match(l)
        if not m: continue
        body = []
        for l2 in lines[i + 1:]:
            if l2.startswith('}'): break
            body.append(l2)
        protos[m.group(2)] = (m.group(1).strip(), parse_params(m.group(3)), '\n'.join(body), pops.get(m.group(2)))
    for m in re.finditer(r'__ASM_VTABLE\((winI\w+),\s*((?:\s*VTABLE_ADD_FUNC\(\w+\)\s*)+)\);', text):
        pre = m.group(1); cls, ver = pre[3:].split('_', 1)
        meths = [x[len(pre) + 1:] for x in re.findall(r'VTABLE_ADD_FUNC\((\w+)\)', m.group(2))]
        ifaces.append((ver, pre, meths))

# ---- argument kinds ----
INT4 = {'uint32_t', 'int32_t', 'int16_t', 'uint16_t', 'int8_t', 'uint8_t', 'bool', 'int', 'unsigned int', 'char'}
INT8 = {'uint64_t', 'int64_t', 'CSteamID', 'CGameID'}
OK64_STRUCT_PTR = {'w_SteamParamStringArray_t *', 'const w_SteamParamStringArray_t *'}


def kind(t, bits):
    t = t.replace('  ', ' ')
    if t in INT4: return 'i'
    if t in INT8: return 'q'
    if t == 'float': return 'f'
    if t == 'double': return 'd'
    if '*' in t:
        if re.search(r'\bstruct w_iface\b|\bw(32|64)?_', t):
            return 'p' if (bits == 64 and t in OK64_STRUCT_PTR) else 'X'
        if t.count('*') >= 2: return 'S' if re.match(r'^(const )?char \*\*$', t) else ('p' if bits == 64 else 'X')
        return 'p'
    return 'X'


def plan(name, bits):
    """how a method is bridged: (kind, ret type, [(type, name, kind)], extra) or None when it is not bridged"""
    if name not in protos: return None
    ret, params, body, pop = protos[name]
    params = params[1:]                                       # _this
    sret = params and params[0][1] == '_ret' and ret.endswith('*') and ret.replace('*', '').strip() == params[0][0].replace('*', '').strip()
    ks = [(t, n, kind(t, bits)) for t, n in (params[1:] if sret else params)]
    if 'create_win_interface' in body:
        vn = re.search(r'create_win_interface\(\s*(\w+)', body).group(1)
        return ('iface', ret, ks, vn, pop)
    if sret:
        st = params[0][0].replace('*', '').strip()
        return ('sret' if st in ('CSteamID', 'CGameID') else 'sretX', ret, ks, st, pop)
    if 'get_unix_buffer( params._ret )' in body: return ('str', ret, ks, None, pop)
    if any(k == 'X' for _, _, k in ks): return ('X', ret, ks, None, pop)
    return ('plain', ret, ks, None, pop)


def mac_slots(meths):
    """Windows order -> Mac (declaration) order: runs of one overloaded name are reversed"""
    base = lambda n: re.sub(r'_\d+$', '', n)
    out, i = [], 0
    while i < len(meths):
        j = i
        while j + 1 < len(meths) and base(meths[j + 1]) == base(meths[i]): j += 1
        out += reversed(meths[i:j + 1]); i = j + 1
    return {m: out.index(m) for m in meths}


o = ['/* Generated by tools/gen_steam.py from the interface tables of Proton\'s lsteamclient. Do not edit. */', '']
n_unsup = {32: 0, 64: 0}; n_meth = 0
st64, st32 = [], []
for ver, pre, meths in ifaces:
    slots = mac_slots(meths)
    v64, v32 = [], []
    for m in meths:
        fn = pre + '_' + m; n_meth += 1
        for bits in (64, 32):
            pl = plan(fn, bits)
            tag = f't{bits}_{len(st64 if bits == 64 else st32)}_{len(v64 if bits == 64 else v32)}'
            (v64 if bits == 64 else v32).append((tag, m, pl, slots[m]))
            if not pl or pl[0] in ('X', 'sretX'): n_unsup[bits] += 1
    st64.append((ver, v64)); st32.append((ver, v32))


def ctype(t):
    if t == '?': return 'void *'
    t = t.replace('struct w_iface *', 'void *').replace('const w_SteamParamStringArray_t *', 'const void *').replace('w_SteamParamStringArray_t *', 'void *')
    return t


# ---- 64-bit thunks ----
o.append('#ifdef STEAM_BRIDGE_64')
for ver, v in st64:
    for tag, m, pl, slot in v:
        if not pl:
            o.append(f'static WINAPI64 uint64_t {tag}(void *self) {{ st_unsup("{ver}", "{m}"); return 0; }}'); continue
        k, ret, ks, extra, pop = pl
        ps = ['st_obj *self'] + (['void *_ret'] if k in ('sret', 'sretX') else []) + [f'{ctype(t)} {n}' for t, n, _ in ks]
        rt = 'void *' if k in ('sret', 'sretX', 'iface') else ctype(ret)
        args = ', '.join(['self->u'] + [n for _, n, _ in ks])
        mt = ', '.join(['void *'] + [ctype(t) for t, _, _ in ks])
        if k == 'X':
            body = f'st_unsup("{ver}", "{m}"); return ({rt})0;' if rt != 'void' else f'st_unsup("{ver}", "{m}");'
        elif k == 'sretX':
            body = f'st_unsup("{ver}", "{m}"); memset(_ret, 0, {zero_size(extra, 64)}); return _ret;'
        elif k == 'sret':
            body = f'{extra} r = ((({extra} (*)({mt}))ST_VT(self, {slot})))({args}); memcpy(_ret, &r, sizeof r); return _ret;'
        elif k == 'iface':
            body = f'void *r = ((void *(*)({mt}))ST_VT(self, {slot}))({args}); return st_wrap({extra}, r);'
        else:
            call = f'(({rt} (*)({mt}))ST_VT(self, {slot}))({args})'
            body = f'{call};' if rt == 'void' else f'return {call};'
        o.append(f'static WINAPI64 {rt} {tag}({", ".join(ps)}) {{ ST_TRACE("{ver}", "{m}"); {body} }}')
for i, (ver, v) in enumerate(st64):
    o.append(f'static void *const st64_vt_{i}[] = {{' + ', '.join(f'(void *){t}' for t, _, _, _ in v) + '};')
o.append('static const st_table st_tables[] = {')
o += [f'    {{"{ver}", st64_vt_{i}, {len(v)}}},' for i, (ver, v) in enumerate(st64)]
o.append('};')
o.append('#endif')

# ---- 32-bit thunks ----
def rd32(t, n, k, w):
    """read one argument from the 32-bit stack slots a[] at word w; returns (C code, words used)"""
    if k == 'q': return f'{ctype(t)} {n}; memcpy(&{n}, &a[{w}], 8);', 2
    if k == 'd': return f'double {n}; memcpy(&{n}, &a[{w}], 8);', 2
    if k == 'f': return f'float {n}; memcpy(&{n}, &a[{w}], 4);', 1
    if k == 'S': return f'const char *{n}_s = 0; uint32_t {n}_g = a[{w}]; const char **{n} = {n}_g ? &{n}_s : 0;', 1
    if k == 'p': return f'{ctype(t)} {n} = ({ctype(t)})(a[{w}] ? P(a[{w}]) : 0);', 1
    return f'{ctype(t)} {n} = ({ctype(t)})a[{w}];', 1


o.append('#ifdef STEAM_BRIDGE_32')
o.append('#define ST_SELF() st_self32()')
for ver, v in st32:
    vid = re.sub(r'\W', '_', ver)
    for tag, m, pl, slot in v:
        pop = (pl[4] if pl else None)
        if pop is None:
            o.append(f'/* {ver}::{m}: no Windows prototype, not bridged */'); continue
        nargs = (pop - 4) // 4
        head = f'NATIVE(st_{vid}, {m}, {nargs})'
        if not pl or pl[0] in ('X', 'sretX'):
            zero = f'if (a[0]) memset(P(a[0]), 0, {zero_size(pl[3], 32)}); return a[0];' if pl and pl[0] == 'sretX' else 'return 0;'
            o.append(f'{head} {{ st_unsup("{ver}", "{m}"); {zero} }}'); continue
        k, ret, ks, extra, _ = pl
        w = 1 if k == 'sret' else 0
        code = []
        for t, n, kk in ks:
            c, used = rd32(t, n, kk, w); code.append(c); w += used
        args = ', '.join(['st_u32()'] + [n for _, n, _ in ks])
        mt = ', '.join(['void *'] + [ctype(t) for t, _, _ in ks])
        post = ' '.join(f'if ({n}_g) *(uint32_t *)P({n}_g) = st_lowstr({n}_s);' for _, n, kk in ks if kk == 'S')
        if k == 'sret':
            call = f'{extra} r = (({extra} (*)({mt}))ST_VT32({slot}))({args}); {post} memcpy(P(a[0]), &r, 8); return a[0];'
        elif k == 'iface':
            call = f'void *r = ((void *(*)({mt}))ST_VT32({slot}))({args}); {post} return st_wrap32({extra}, r);'
        elif k == 'str':
            call = f'const char *r = ((const char *(*)({mt}))ST_VT32({slot}))({args}); {post} return st_lowstr(r);'
        else:
            rt = ctype(ret)
            fcall = f'(({rt} (*)({mt}))ST_VT32({slot}))({args})'
            if rt == 'void': call = f'{fcall}; {post} return 0;'
            elif rt == 'float': call = f'float r = {fcall}; {post} return ret_double(r);'
            elif rt == 'double': call = f'double r = {fcall}; {post} return ret_double(r);'
            elif rt in ('uint64_t', 'int64_t'): call = f'{rt} r = {fcall}; {post} return (uint64_t)r;'
            elif '*' in rt: call = f'void *r = (void *){fcall}; {post} return st_low32(r);'
            else: call = f'{rt} r = {fcall}; {post} return (uint32_t)r;'
        o.append(f'{head} {{ ST_TRACE("{ver}", "{m}"); ' + ' '.join(code) + f' {call} }}')
    o.append(f'static const char *const st32_m_{vid}[] = {{' + ', '.join(f'"{m}"' for _, m, pl, _ in v) + '};')
o.append('static const st_table32 st_tables32[] = {')
for ver, v in st32:
    vid = re.sub(r'\W', '_', ver)
    o.append(f'    {{"{ver}", "st_{vid}", st32_m_{vid}, {len(v)}}},')
o.append('};')
o.append('#endif')

# ---- callback structs that differ between Windows and the Mac ----
ug = open(os.path.join(src, 'unixlib_generated.cpp')).read()
conv = {}   # (u struct, w struct) -> [(field, is array)]
for m in re.finditer(r'(u64_\w+)::operator (w(?:32|64)_\w+)\(\) const\s*\{(.*?)\n\}', ug, re.S):
    conv[(m.group(1), m.group(2))] = re.findall(r'ret\.(\w+) = this->\w+;', m.group(3))


def table(name):
    i = ug.index(name + '[] =')
    blk = ug[i:ug.index('};', i)]
    return re.findall(r'\{ (\d+), (\d+), (\d+), (\d+), \[\]\( void \*d, const void \*s \)\{ \*\((\w+) \*\)d = \*\(const (\w+) \*\)s; \} \}', blk)


xs = ug.index('#if defined(__x86_64__) || defined(__aarch64__)', ug.index('const struct callback_def'))
ug64 = ug[ug.rindex('#if', 0, ug.index('const struct callback_def callback_data[]', xs) + 1):]
cb64 = re.findall(r'\{ (\d+), (\d+), (\d+), (\d+), \[\]\( void \*d, const void \*s \)\{ \*\((\w+) \*\)d = \*\(const (\w+) \*\)s; \} \}',
                  ug64[ug64.index('wow64_callback_data[] ='):ug64.index('};', ug64.index('wow64_callback_data[] ='))])
cb64b = re.findall(r'\{ (\d+), (\d+), (\d+), (\d+), \[\]\( void \*d, const void \*s \)\{ \*\((\w+) \*\)d = \*\(const (\w+) \*\)s; \} \}',
                   ug64[ug64.index('\nconst struct callback_def callback_data[] ='):ug64.index('};', ug64.index('\nconst struct callback_def callback_data[] ='))])
o.append('')
o.append('/* callbacks whose Windows layout differs from the Mac\'s: id, Windows size, Mac size, converter */')
fns = []
for lst, tag in ((cb64b, '64'), (cb64, '32')):
    rows = []
    for i, (cid, sdk, wsz, usz, wt, ut) in enumerate(lst):
        flds = conv.get((ut, wt))
        if flds is None: continue
        fn = f'cv{tag}_{i}'
        body = ' '.join(f'memcpy(&d->{f}, &s->{f}, sizeof d->{f} < sizeof s->{f} ? sizeof d->{f} : sizeof s->{f});' for f in flds)
        fns.append(f'static void {fn}(void *dv, const void *sv) {{ {wt} *d = dv; const {ut} *s = sv; {body} }}')
        rows.append(f'    {{{cid}, {wsz}, {usz}, {fn}}},')
    fns.append(f'static const st_cb st_cb{tag}[] = {{\n' + '\n'.join(rows) + '\n    {0, 0, 0, 0}};')
o += fns
open(os.path.join(root, 'w64/steam_gen.h'), 'w').write('\n'.join(o) + '\n')

# the struct definitions the converters use, from Proton's header, made plain C for a 64-bit Mac compiler
sh = open(os.path.join(src, 'steamclient_structs_generated.h')).read()
open(os.path.join(root, 'w64/steam_structs.h'), 'w').write(
    '/* Generated by tools/gen_steam.py from Proton\'s steamclient_structs_generated.h. Do not edit. */\n' + sh)
print(f'{len(ifaces)} interface versions, {n_meth} methods; not bridged: {n_unsup[64]} (64-bit), {n_unsup[32]} (32-bit); '
      f'callback converters {len(cb64b)} (64-bit), {len(cb64)} (32-bit)')
