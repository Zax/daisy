#!/usr/bin/env python3
"""daisy64.py <program folder> <exe> <app name> [--skip dll,...] [--shaders dir] [--fresh file]: inspect, rewrite and bundle a 64-bit Windows program.
Modules are prepared here; the Mac code is compiled on this Mac (DAISY_HOST=local, the default) or on the test Mac named in DAISY_HOST.
DAISY_DATA: the folder of the developer's own build data (system DLLs, shader tools); the app passes each path itself."""
import sys; sys.dont_write_bytecode = True   # no .pyc cache: it records the folder the tools ran from
import sys, os, subprocess, shutil, hashlib
H = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); sys.path.insert(0, H + '/pe2mac'); import pe64
folder, exe, name = sys.argv[1:4]; opt = lambda k, d='': sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
# --arch: only x86_64 so far. A 64-bit program's code is kept byte for byte and runs in place, which needs an x86-64
# CPU (Rosetta on Apple silicon); native arm64 needs the lifter (pe2mac/lift_a64.py) in 64-bit mode, see docs/ARM64.md
if opt('--arch', os.environ.get('DAISY_ARCH64', 'x86_64')) != 'x86_64':
    raise SystemExit('daisy64: --arch ' + opt('--arch', os.environ.get('DAISY_ARCH64', '')) + ': 64-bit programs can only be built for x86_64 so far (docs/ARM64.md)')
skip = set(filter(None, opt('--skip').lower().split(','))); B = f'{H}/build/app_{name}'; shutil.rmtree(B, ignore_errors=True); os.makedirs(B + '/src')
DATA = os.environ.get('DAISY_DATA') or os.path.join(os.path.dirname(H), 'pe2mac-data')
SYS = os.environ.get('DAISY_SYS') or os.path.join(DATA, 'z64/sys'); NATIVE = ('api-ms-', 'ext-ms-', 'ucrtbase', 'msvcrt.', 'dbghelp', 'd3dcompiler', 'xinput', 'libgcc_s_seh-1.dll_')
files = {f.lower(): os.path.join(SYS, f) for f in os.listdir(SYS)}; files.update({f.lower(): os.path.join(folder, f) for f in os.listdir(folder)}); order, seen = [], set()
def visit(f):
    if f in seen: return
    seen.add(f)
    for d in sorted({d for d, _ in pe64.PE64(files[f]).imports()}):
        if d in files and d not in skip and not d.startswith(NATIVE): visit(d)
    if any('__CxxFrameHandler' in (n if isinstance(n, (list, tuple)) else [n]) for d, n in pe64.PE64(files[f]).imports()) and 'vcruntime140.dll' in files: visit('vcruntime140.dll')
    order.append(f)
    b = open(files[f], 'rb').read().lower()   # libraries loaded by name while running are built in too
    for x in sorted(os.listdir(folder)):
        x = x.lower()
        if x.endswith('.dll') and x not in skip and not x.startswith(NATIVE) and (x.encode() in b or x.encode('utf-16le') in b):
            try: visit(x)
            except Exception as e: print('not built', x, e)
import re as _re
sys.path.insert(0, H + '/tools'); from anticheat import AC, found as _found   # left out, and the app gets no network (single player only)
_atop = opt('--top') or folder; _atop = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(_atop)))) if os.path.abspath(_atop).endswith('Binaries/Win64') else _atop
_ac = _found(_atop); skip |= {f for f in files if AC.search(f)}; offline = '--offline' in sys.argv or bool(_ac)
if _ac: print('anti-cheat left out:', ', '.join(_ac[:6]), '- built for single player, network off')
plug = []   # add-in libraries below the program's folder are built in too
for d, _, fs in os.walk((opt('--top') or folder) if '--plugins' in sys.argv else folder):
    for f in fs:
        if not _re.match(r'^[A-Za-z0-9._+ -]+$', f) or AC.search(f) or AC.search(d): continue
        if f.lower().endswith('.pyd') or (d.rstrip('/') != folder.rstrip('/') and f.lower().endswith('.dll') and '--plugins' in sys.argv): files.setdefault(f.lower(), os.path.join(d, f)); plug.append(f.lower())
for f in sorted(plug):
    try:
        if pe64.PE64(files[f]).is64 and f not in skip: visit(f)
    except Exception as e: print('not built', f, e)
order = [f for f in order if f != exe.lower()]; seen.discard(exe.lower()); visit(exe.lower()); order.remove(exe.lower()); order.append(exe.lower()); base = 0x200000000; regs = []
def progress(stage, done, total): print('@P %s %.4f' % (stage, min(1.0, done / total) if total else 1.0), flush=True)   # read by app/convert.sh for the progress bar
_tot = sum(os.path.getsize(files[f]) for f in order); _done = 0
for i, f in enumerate(order):
    pe64.inspect(files[f]); p = pe64.PE64(files[f]); pfx = 'm%d' % i; b = None
    if f != exe.lower(): b = base; base += (p.size + 0x2ffffff) & ~0xffffff
    pe64.build(files[f], pfx, f'{B}/src/{pfx}', b, tables_ok=True); regs.append(pfx)
    s = open(f'{B}/src/{pfx}.s').read().replace(f'{B}/src/', ''); open(f'{B}/src/{pfx}.s', 'w').write(s)
    _done += os.path.getsize(files[f]); progress('rewrite', _done, _tot)
open(B + '/src/mods.c', 'w').write('#include "w64/w64.h"\n' + ''.join(f'extern const w64_mod {r}_mod;\n' for r in regs) + 'const w64_mod *const app_mods[] = {' + ','.join(f'&{r}_mod' for r in regs) + ',0};\n')
_t = opt('--top') or folder; _s = os.path.relpath(folder, _t); _s = '' if _s == '.' else _s
if '--plugin' in sys.argv:   # a VST 2 plug-in DLL: the helper its shim starts (tests/w64/plug_main.c)
    open(B + '/src/exe_main.c', 'w').write(open(H + '/tests/w64/plug_main.c').read())
else: open(B + '/src/exe_main.c', 'w').write(('#define EXE_FRESH "%s"\n#define EXE_SUB "%s"\n#define EXE_ARGS "%s"\n#define EXE_JIT %d\nint w64_offline = %d;\n' % (opt('--fresh'), _s, opt('--args'), '--jit' in sys.argv, offline)) + open(H + '/tests/w64/exe_main.c').read().replace('../../w64/w64.h', 'w64/w64.h'))
flags = ' '.join(open(f'{B}/src/{r}.flags').read().replace('\n', ' ') for r in regs); open(B + '/src/flags', 'w').write(flags)
shutil.copytree(H + '/w64', B + '/src/w64')
skip |= {'steamclient64.dll', 'steamclient.dll'}   # Steam's client is the bridge (w64/steam64.m), never the game's copy
_steam = 'steam_api64.dll' in {f.lower() for f in os.listdir(folder)}
if _steam:   # the bridge's tables are made on this Mac from Valve's own download (tools/steam_sdk.py), never shipped
    _r = subprocess.run([sys.executable, '-I', '-B', H + '/tools/steam_sdk.py', H], capture_output=True, text=True)
    print('steam bridge:', (_r.stdout.strip() or _r.stderr.strip() or 'FAILED: no answer').splitlines()[-1]); _steam = _r.returncode == 0
    if _steam:
        for _o in ('steam_gen.h', 'steam_structs.h'): shutil.copy(H + '/w64/' + _o, B + '/src/w64/' + _o)
if not _steam: os.remove(B + '/src/w64/steam64.m')   # the bridge only for a Steam game whose tables could be made
shutil.copytree(H + '/m32/shim', B + '/src/m32/shim')   # the plug-in protocol the window layer's plug-in editor uses (w64/plugwin.h)
if opt('--post'): shutil.copy(H + '/tests/d3d11/post.m', B + '/src/post.m')
sh = opt('--shaders'); res = B + '/Resources'; os.makedirs(res)
if sh and any(f.endswith('.dxbc') for f in os.listdir(sh)): subprocess.run([sys.executable, '-I', H + '/tools/build_dx11lib.py', sh, res], check=True)
d9 = sh and os.path.join(sh, 'd3d9')   # Direct3D 9 shaders the program asked for (recipes) -> their own library
if d9 and os.path.isdir(d9) and any(f.endswith('.recipe') for f in os.listdir(d9)): subprocess.run([sys.executable, '-I', H + '/tools/build_shaderlib.py', d9, res + '/shaders9.metallib'], check=True)
sc = opt('--sc')   # Direct3D 12: requests saved by a learning run -> converted shaders
if sc and os.path.isdir(sc):
    # a shader that cannot be built is reported and left out; the program still builds and draws everything else
    g = subprocess.run([sys.executable, '-I', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'gsmerge.py'), sc])
    c = subprocess.run([os.environ.get('DAISY_CONV12', os.path.join(DATA, 'dxilconv/conv12')), sc, sc + '/out'])
    if g.returncode or c.returncode: print(f'shaders: merge rc={g.returncode}, convert rc={c.returncode}; some recorded shaders were not built')
    if os.path.isdir(sc + '/out'): shutil.copytree(sc + '/out', res + '/sc', dirs_exist_ok=True); print('shaders: %d converted' % len([f for f in os.listdir(sc + '/out') if f.endswith('.metallib')]))
host = os.environ.get('DAISY_HOST', 'local'); R = f'pe2mac-run/app_{name}'
script = f'''cd {R} && rm -f bin && clang -arch x86_64 -O1 -g -fdebug-prefix-map=$PWD=. -ffile-prefix-map=$PWD=. -Wl,-oso_prefix,$PWD/ -Wno-everything -Wl,-no_pie -Wl,-no_fixup_chains -Wl,-w -Wl,-no_compact_unwind -Wl,-pagezero_size,0x10000 -Wl,-image_base,0x100000000 -framework Cocoa -framework Metal -framework QuartzCore -framework IOSurface -framework OpenGL -framework AudioToolbox -framework GameController -I src -o bin src/*.c $(ls src/*.m 2>/dev/null) $(ls src/m*.s) src/w64/*.c src/w64/*.s src/w64/*.m -Wa,-Isrc $(cat src/flags) 2>&1 | grep -E 'error|Undefined|"_' | head -20
A={name}.app; rm -rf $A; mkdir -p $A/Contents/MacOS $A/Contents/Resources; cp bin $A/Contents/MacOS/{name}; cp -R Resources/* $A/Contents/Resources/ 2>/dev/null
printf '<?xml version="1.0"?><plist version="1.0"><dict><key>CFBundleExecutable</key><string>{name}</string><key>CFBundleIdentifier</key><string>daisy.{name}</string><key>CFBundleName</key><string>{name}</string><key>CFBundlePackageType</key><string>APPL</string><key>NSHighResolutionCapable</key><false/></dict></plist>' > $A/Contents/Info.plist; codesign -s - -f $A 2>/dev/null; ls -la $A/Contents/MacOS | tail -1'''
top = opt('--top') or folder; sub = os.path.relpath(folder, top); sub = '' if sub == '.' else sub
if host == 'local':   # build on this Mac: the app and the program's files go to DAISY_OUT (default build/run/app_<name>)
    L = os.path.abspath(os.environ.get('DAISY_OUT') or f'{H}/build/run/app_{name}'); os.makedirs(L + '/data', exist_ok=True)
    for d in ('src', 'Resources'): shutil.rmtree(f'{L}/{d}', ignore_errors=True)
    subprocess.run(['rsync', '-a', B + '/src', B + '/Resources', L + '/'], check=True)
    import time, concurrent.futures as cf
    def tree_bytes(d):
        n = 0
        for r, _, fs in os.walk(d):
            for f in fs:
                if not f.lower().endswith('.exe'):
                    try: n += os.lstat(os.path.join(r, f)).st_size
                    except OSError: pass
        return n
    tot = tree_bytes(top); cp = subprocess.Popen(['rsync', '-a', '--exclude', '*.exe', top.rstrip('/') + '/', L + '/data/'])
    while cp.poll() is None: progress('data', tree_bytes(L + '/data'), tot); time.sleep(0.5)
    if cp.returncode: sys.exit('could not copy the program files')
    progress('data', 1, 1)
    # compile each source on its own, in parallel, so the progress bar can count them; then link
    os.chdir(L); shutil.rmtree('obj', ignore_errors=True); os.makedirs('obj')
    srcs = sorted([f'src/{f}' for f in os.listdir('src') if f.endswith(('.c', '.m')) or (f.startswith('m') and f.endswith('.s'))] + [f'src/w64/{f}' for f in os.listdir('src/w64') if f.endswith(('.c', '.s', '.m'))])
    cc = ['clang', '-arch', 'x86_64', '-O1', '-g', f'-fdebug-prefix-map={L}=.', f'-ffile-prefix-map={L}=.', '-Wno-everything', '-I', 'src', '-Wa,-Isrc', '-c']
    one = lambda f: subprocess.run(cc + [f, '-o', 'obj/' + f.replace('/', '_') + '.o'], capture_output=True, text=True)
    stot = sum(os.path.getsize(f) for f in srcs); sdone = 0; bad = []
    with cf.ThreadPoolExecutor(os.cpu_count() or 4) as ex:
        for f, r in zip(srcs, ex.map(one, srcs)):
            sdone += os.path.getsize(f); progress('compile', sdone, stot)
            if r.returncode: bad += [l for l in (r.stdout + r.stderr).splitlines() if 'error' in l][:5] or [f'{f}: compile failed']
    if bad: print('\n'.join(bad[:20])); sys.exit('compile failed')
    objs = ['obj/' + f.replace('/', '_') + '.o' for f in srcs]
    r = subprocess.run(['clang', '-arch', 'x86_64', '-g', f'-Wl,-oso_prefix,{L}/', '-Wl,-no_pie', '-Wl,-no_fixup_chains', '-Wl,-w', '-Wl,-no_compact_unwind', '-Wl,-pagezero_size,0x10000', '-Wl,-image_base,0x100000000',
                        '-framework', 'Cocoa', '-framework', 'Metal', '-framework', 'QuartzCore', '-framework', 'IOSurface', '-framework', 'OpenGL', '-framework', 'AudioToolbox', '-framework', 'GameController', '-o', 'bin'] + objs + open('src/flags').read().split(), capture_output=True, text=True)
    if r.returncode: print('\n'.join([l for l in (r.stdout + r.stderr).splitlines() if 'error' in l or 'Undefined' in l or '"_' in l or 'referenced from' in l][:20])); sys.exit('link failed')
    progress('compile', 1, 1); shutil.rmtree('obj', ignore_errors=True)
    subprocess.run(['bash', '-s'], input=f'cd "{L}" && ' + script.split('\n', 1)[1], text=True, check=True)
else:
    subprocess.run(['ssh', host, f'rm -rf {R}/src {R}/Resources; mkdir -p {R}/data'], check=True); subprocess.run(['rsync', '-a', B + '/src', B + '/Resources', f'{host}:{R}/'], check=True)
    subprocess.run(['rsync', '-a', '--exclude', '*.exe', top.rstrip('/') + '/', f'{host}:{R}/data/'], check=True)
    subprocess.run(['ssh', host, 'bash -s'], input=script, text=True)
