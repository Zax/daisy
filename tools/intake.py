#!/usr/bin/env python3
"""intake.py <installer, archive or folder> <output folder>: unpack a game the user owns and pick its program.
Prints one JSON line: {folder, exe, bits, top, engine}. Folders may be a Steam download (steamapps/common/<game>)."""
import sys; sys.dont_write_bytecode = True   # no .pyc cache: it records the folder the tools ran from
import sys, os, re, subprocess, json, glob, struct, shutil
src, out = sys.argv[1], sys.argv[2]; SKIP = ('unins', 'crash', 'redist', 'setup', 'vcredist', 'dxsetup', 'prereq', 'dotnet', 'launcher', 'config', 'updater', 'server', 'editor', 'helper', 'touchup', 'start_protected_game', 'easyanticheat', 'eac_', 'battleye', 'beservice', '_be.exe')
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); import anticheat
def unpack(f, d, depth=0):
    os.makedirs(d, exist_ok=True); head = open(f, 'rb').read(4 << 20)
    if b'Inno Setup' in open(f, 'rb').read():
        r = subprocess.run([sys.executable, '-I', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'inno.py'), f, d], capture_output=True, text=True)
        if r.returncode: sys.exit((r.stderr or r.stdout).strip()[-300:])
        return
    for c in [['7zz', 'x', '-y', '-o' + d, f], ['/usr/bin/tar', '-xf', f, '-C', d], ['unshield', '-d', d, 'x', f]]:
        if not shutil.which(c[0]): continue
        shutil.rmtree(d); os.makedirs(d)
        if subprocess.run(c, capture_output=True).returncode == 0 and os.listdir(d): break
    else: sys.exit('cannot unpack ' + f)
    if depth < 2:   # an archive or a first-stage installer may hold the real one
        for g in glob.glob(d + '/**/*', recursive=True):
            if g.lower().endswith(('.msi', '.cab', '.7z', '.zip', '.rar')) and os.path.getsize(g) > 20e6 and not exes(d): unpack(g, g + '_x', depth + 1)
def pe(f):
    try:
        with open(f, 'rb') as h: b = h.read(4096)
        o = struct.unpack_from('<I', b, 60)[0]; return {0x8664: 64, 0x14c: 32}.get(struct.unpack_from('<H', b, o + 4)[0]) if b[:2] == b'MZ' and b[o:o+4] == b'PE\0\0' else None
    except Exception: return None
# a game's own tools, shipped beside it (Valve's map compilers outweigh portal2.exe and were picked as the game)
TOOLS = {'vbsp', 'vvis', 'vrad', 'hlmv', 'hammer', 'hammerplusplus', 'studiomdl', 'vtex', 'vpk', 'bspzip', 'captioncompiler',
         'shadercompile', 'height2normal', 'motionmapper', 'qc_eyes', 'dmxconvert', 'dmxedit', 'glview', 'demoinfo', 'vbspinfo',
         'mksheet', 'normal2ssbump', 'splitskybox', 'vtf2tga', 'tgadiff', 'vice', 'unrealcef', 'crashreportclient', 'ue4prereqsetup_x64',
         'addoninstaller', 'elementviewer', 'makescenesimage', 'hlfaceposer', 'srcds', 'srcds_console', 'vmpi_service', 'vmpi_transfer', 'captioncompiler'}
def gui(f):
    """a windowed program (subsystem 2) outranks a console one beside it: Xash3D's model tool mdldec.exe is bigger
    than the game and was picked"""
    try:
        with open(f, 'rb') as h: d = h.read(4096)
        o = struct.unpack_from('<I', d, 0x3c)[0]; return struct.unpack_from('<H', d, o + 24 + 68)[0] == 2
    except Exception: return False
def norm(s): return re.sub(r'[^a-z0-9]', '', s.lower())
def exes(d):
    r = []; root = norm(os.path.basename(os.path.normpath(d)))
    for g in glob.glob(d + '/**/*.exe', recursive=True):
        n = os.path.basename(g).lower(); b = pe(g)
        if not b or any(k in n for k in SKIP) or n[:-4] in TOOLS: continue
        # installers of Windows parts that Steam and other stores keep beside a game (.NET, Visual C++, DirectX)
        if re.search(r'(^|/)(_commonredist|commonredist|redist|redistributables?|_redist|directx|dotnet|vcredist|prereq[a-z]*)(/|$)', os.path.relpath(os.path.dirname(g), d).lower().replace(os.sep, '/')) \
                or re.match(r'(ndp\d|vc_?redist|dxsetup|dotnetfx|oalinst|physx|xnafx|dxwebsetup)', n): continue
        s = os.path.getsize(g); q = os.path.dirname(g); dat = glob.glob(glob.escape(g[:-4]) + '_Data')
        # the program named after the game's folder is the game, even when a tool beside it is bigger
        src = os.path.isfile(os.path.join(os.path.dirname(g), 'bin', 'engine.dll'))   # a Source engine game: its launcher sits above bin\\engine.dll
        r.append((s + (1 << 39 if gui(g) else 0) + (1 << 40 if dat or 'shipping' in n else 0) + (1 << 41 if root and norm(n[:-4]) == root else 0) + (1 << 42 if src else 0) + (b == 64) * (1 << 20), g, b))
    return sorted(r, reverse=True)
def sections(f):
    try:
        with open(f, 'rb') as h: b = h.read(4096)
        o = struct.unpack_from('<I', b, 60)[0]; n, opt = struct.unpack_from('<H', b, o + 6)[0], struct.unpack_from('<H', b, o + 20)[0]
        return [b[o + 24 + opt + 40 * i:o + 32 + opt + 40 * i].rstrip(b'\0').decode('latin-1').lower() for i in range(n)]
    except Exception: return []
pick = None
if os.path.isdir(src): out = src
else:
    try: unpack(src, out)
    except SystemExit: pass
    if not exes(out) and pe(src):   # a game's own program dropped by itself (not an installer or archive): its folder is the game
        f0 = os.path.dirname(os.path.abspath(src)); home = os.path.expanduser('~')
        if f0 in ('/', home) or f0 in [os.path.join(home, x) for x in ('Downloads', 'Desktop', 'Documents')]:
            sys.exit("drop the game's whole folder, not only its program")
        out, pick = f0, os.path.abspath(src)
e = exes(out)
if pick: e = [x for x in e if x[1] == pick] or [(0, pick, pe(pick))]
if not e: sys.exit('no Windows program found')
if '.bind' in sections(e[0][1]): sys.exit("the game's program is locked by Steam's DRM (SteamStub), which DAISY cannot rewrite")
_, g, b = e[0]; f = os.path.dirname(g); top = f; eng = ''
def clr(x):   # a .NET assembly: its PE has a CLR runtime header (data directory 14)
    try:
        with open(x, 'rb') as h: d = h.read(4096)
        o = struct.unpack_from('<I', d, 0x3c)[0] + 24; dd = o + (112 if struct.unpack_from('<H', d, o)[0] == 0x20b else 96)
        return struct.unpack_from('<I', d, dd + 14 * 8)[0] != 0
    except Exception: return False
# .NET and Unity Mono programs compile their code while running (a JIT); DAISY rewrites code ahead of time, so the app
# it made started and did nothing (HandBrake). Say so instead.
if clr(g) or os.path.exists(os.path.splitext(g)[0] + '.runtimeconfig.json') or os.path.exists(f + '/hostfxr.dll') \
        or clr(os.path.splitext(g)[0] + '.dll'):
    sys.exit(f'{os.path.basename(g)} is a .NET program, which makes its code while it runs; DAISY cannot rewrite it ahead of time')
if os.path.exists(f + '/UnityPlayer.dll') and not os.path.exists(f + '/GameAssembly.dll') and os.path.isdir(f + '/MonoBleedingEdge'):
    sys.exit(f'{os.path.basename(g)} is a Unity Mono game, which makes its code while it runs; DAISY cannot rewrite it ahead of time')
if f.replace('\\', '/').endswith('Binaries/Win64'): top = os.path.dirname(os.path.dirname(os.path.dirname(f))); eng = 'Unreal'
elif os.path.exists(f + '/UnityPlayer.dll'): eng = 'Unity IL2CPP' if os.path.exists(f + '/GameAssembly.dll') else 'Unity Mono (makes code while running: not supported)'
print(json.dumps(dict(folder=f, exe=os.path.basename(g), bits=b, top=top, engine=eng, anticheat=anticheat.found(top), offline=bool(anticheat.found(top)))))
