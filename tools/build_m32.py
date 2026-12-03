"""build_m32.py <32-bit Mac executable> <out dir> [--lib <32-bit dylib or framework binary>]...: rewrite an old 32-bit
Mac program (and the libraries it ships) and link them with the m32 runtime into one 64-bit executable
(<out dir>/program). Each original image is placed in the new binary at its own addresses."""
import sys; sys.dont_write_bytecode = True
import os, re, subprocess
H = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); sys.path.insert(0, H)
from pe2mac.macho32 import MachO
args = sys.argv[1:]; libs = []
plugin = '--plugin' in args                     # a plug-in bundle: no main; the runtime's plug-in host drives it
if plugin: args.remove('--plugin')
while '--lib' in args:
    k = args.index('--lib'); libs.append(os.path.abspath(args[k + 1])); del args[k:k + 2]
src, out = os.path.abspath(args[0]), os.path.abspath(args[1]); os.makedirs(out, exist_ok=True)
images, flags, used, main_at, kind = [src] + libs, [], [], None, None
next_base = 0x30000000                          # where images built to be moved (linked at address 0) are placed
for k, path in enumerate(images):
    slide = 0
    if min(va for _, va, _, _, _ in MachO(path).segments) < 0x1000:
        slide, next_base = next_base, next_base + 0x1000000
    r = subprocess.run([sys.executable, '-I', '-B', H + '/pe2mac/macho32.py', path, f'm{k}', f'{out}/m{k}.s'] + (['--slide', hex(slide)] if slide else []), capture_output=True, text=True)
    print(r.stdout.strip() or r.stderr.strip())
    if r.returncode: sys.exit(1)
    if k == 0 and plugin:
        main_at, kind = '0', 2
    elif k == 0:
        m = re.search(r'main: (0x[0-9a-f]+) \((\w+)\)', r.stdout)
        if not m or m.group(2) not in ('SDL_main', 'main'): sys.exit('the program\'s main function was not found: not supported yet')
        if os.environ.get('M32_REQUIRE_SDL') and m.group(2) != 'SDL_main': sys.exit('not an SDL program (skipped on the first pass)')
        main_at, kind = m.group(1), 0 if m.group(2) == 'SDL_main' else 1
    img = MachO(path, slide)
    if slide:                                   # the moved image's bytes, with its pointers adjusted
        open(f'{out}/m{k}.img', 'wb').write(img.b); path = f'{out}/m{k}.img'
    with open(f'{out}/image{k}.s', 'w') as f:        # each original segment, at its original address, writable
        for i, (seg, vmaddr, vmsize, fileoff, filesize) in enumerate(img.segments):
            if any(vmaddr < b and a < vmaddr + vmsize for a, b in used):
                sys.exit(f'{os.path.basename(path)}: its segment {seg} overlaps another image (libraries that must be moved are not supported yet)')
            used.append((vmaddr, vmaddr + vmsize))
            n = f'__m{k}s{i}'; f.write(f'.section {n},__d\n')
            if filesize: f.write(f'.incbin "{path}", {fileoff}, {min(filesize, vmsize)}\n')
            if vmsize > filesize: f.write(f'.space {vmsize - filesize}\n')
            flags += [f'-Wl,-segaddr,{n},{vmaddr:#x}', f'-Wl,-segprot,{n},rw,rw']
mods = ''.join(f'extern const m32_mod m{k}_mod;\n' for k in range(len(images)))
open(out + '/gen.c', 'w').write(f'#include "m32.h"\n{mods}const m32_mod *const m32_modules[] = {{{", ".join(f"&m{k}_mod" for k in range(len(images)))}, 0}};\n'
                                f'const uint32_t m32_main = {main_at};\nconst uint32_t m32_main_kind = {kind};\n')
rt = [f'{H}/m32/{x}' for x in sorted(os.listdir(H + '/m32')) if x.endswith(('.c', '.m', '.s'))] + [H + '/runtime/glue.s', H + '/runtime/lowheap.c']
cmd = ['clang', '-target', 'x86_64-apple-macos13', '-O1', '-g', '-w', '-I', H + '/m32', '-I', H + '/runtime', f'-ffile-prefix-map={H}=.', f'-ffile-prefix-map={out}=.',
       '-o', out + '/program'] + [f'{out}/{x}{k}.s' for k in range(len(images)) for x in ('m', 'image')] + [out + '/gen.c'] + rt + flags + \
      ['-Wl,-pagezero_size,0x1000', '-Wl,-image_base,0xa0000000', '-Wl,-no_pie', '-Wl,-no_fixup_chains', '-Wl,-w',
       '-framework', 'Cocoa', '-framework', 'AudioToolbox', '-framework', 'AVFoundation', '-framework', 'QuartzCore', '-framework', 'ImageIO', '-framework', 'CoreGraphics', '-framework', 'Carbon', '-framework', 'Quartz', '-lffi']
r = subprocess.run(cmd, capture_output=True, text=True)
print('\n'.join(l for l in r.stderr.splitlines() if 'error' in l or 'ndefined' in l or '"_' in l or 'referenced from' in l)[:3000] if r.returncode else 'linked ' + out + '/program')
sys.exit(r.returncode)
