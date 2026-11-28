"""steam_appid.py <program folder> [<game folder>]: prints the Steam app id of a game downloaded by Steam or steamcmd,
from the appmanifest_<id>.acf Steam keeps beside the download (steamcmd: <folder>/steamapps; a Steam library:
<library>/steamapps/common/<game> with the manifests in <library>/steamapps). Prints nothing for any other game.
The Steam bridge needs it to tell Steam for Mac which game is asking (as steam_appid.txt does on Windows)."""
import glob, os, re, sys
start = [os.path.abspath(p) for p in sys.argv[1:] if p]
seen = set()
for s in start:
    d = s
    for _ in range(6):
        for m in glob.glob(os.path.join(d, 'steamapps', 'appmanifest_*.acf')) + glob.glob(os.path.join(d, 'appmanifest_*.acf')):
            if m in seen: continue
            seen.add(m)
            try: t = open(m, errors='replace').read()
            except OSError: continue
            inst = re.search(r'"installdir"\s+"([^"]+)"', t); aid = re.search(r'"appid"\s+"(\d+)"', t)
            if not aid: continue
            # in a library several games share the folder: the one whose install folder holds this program
            if inst and os.sep + 'common' + os.sep in s and (os.sep + inst.group(1).lower() + os.sep) not in (s.lower() + os.sep): continue
            print(aid.group(1)); sys.exit(0)
        d = os.path.dirname(d)
