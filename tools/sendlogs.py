"""Sends DAISY's logs to NullMoth so a failed conversion or a crashing game can be fixed.

    sendlogs.py <app version> <notes> <contact>
    prints  SENT <report id>  |  SAVED <zip path>: <why the upload failed>  |  FAILED: <why>

Only DAISY's own files go in: the last conversion's log, the converter's working logs, converted plug-ins' logs,
crash reports of converted apps from the last 7 days, and the Mac's model, chip and macOS version. The user's name,
home folder and computer name are replaced in every file before anything leaves the Mac, and crash reports lose
their device keys. The person pressed Send after seeing that list (that is the consent the server asks for)."""
import base64, glob, io, json, os, re, subprocess, sys, time, zipfile

HOME = os.path.expanduser('~'); USER = os.path.basename(HOME)
D = os.path.join(HOME, 'Library/Application Support/DAISY')
URL = os.environ.get('DAISY_LOG_URL') or 'https://nullmothsystems.com/api/upload'   # the override is for tests only
CAP = 1 << 20          # per file, the END of a long log: that is where a build or a run failed
MAX_CRASHES = 10       # newest first; one game crashing ten times says what one report says


def sh(*a):
    try: return subprocess.run(a, capture_output=True, text=True, timeout=10).stdout.strip()
    except Exception as e: return f'({e.__class__.__name__})'


def full_name():   # the account's full name ("First Last"), and each part of it on its own
    try:
        import pwd; g = pwd.getpwuid(os.getuid()).pw_gecos.split(',')[0].strip()
    except Exception: return []
    return [g] + g.split() if g else []
NAMES = sorted({w for w in (USER, *full_name(), sh('/usr/sbin/scutil', '--get', 'ComputerName'), sh('/usr/sbin/scutil', '--get', 'LocalHostName'),
                            sh('/bin/hostname').split('.')[0]) if w and len(w) > 2 and not w.startswith('(')}, key=len, reverse=True)
DEVICE_KEYS = re.compile(r'(?im)^(.*(?:crash ?reporter ?key|incident ?identifier|sleep/wake uuid|beta ?identifier|deviceIdentifier)\W+).*$')


def scrub(t):
    t = t.replace(HOME, '~').replace(os.path.realpath(HOME), '~')
    for w in NAMES: t = re.sub(re.escape(w), 'USER' if w == USER else 'MAC', t, flags=re.I)
    return DEVICE_KEYS.sub(r'\1(removed)', t)


def tail(p):
    with open(p, 'rb') as f:
        f.seek(0, 2); n = f.tell(); f.seek(max(0, n - CAP)); b = f.read()
    return ('[... start cut ...]\n' if n > CAP else '') + b.decode('utf-8', 'replace')


def files():
    out = []
    for p in [os.path.join(D, 'last-run.log'), os.path.join(D, 'work', 'intake.err')] + \
             sorted(glob.glob(os.path.join(D, 'work', '**', '*.log'), recursive=True))[:40] + \
             sorted(glob.glob(os.path.join(HOME, 'Library/Logs/DAISY', '*.log')), key=os.path.getmtime, reverse=True)[:20]:
        if os.path.isfile(p): out.append((p, 'logs/' + os.path.relpath(p, HOME).replace('/', '_')))
    week = time.time() - 7 * 86400; crashes = []
    for p in glob.glob(os.path.join(HOME, 'Library/Logs/DiagnosticReports', '*.ips')):
        try:
            if os.path.getmtime(p) < week: continue
            with open(p, 'rb') as f: head = f.read(4096)
        except OSError: continue
        if re.search(rb'"bundleID"\s*:\s*"daisy\.', head): crashes.append(p)
    crashes.sort(key=os.path.getmtime, reverse=True)
    return out + [(p, 'crashes/' + os.path.basename(p)) for p in crashes[:MAX_CRASHES]]


def system(version):
    return '\n'.join([f'DAISY {version}', 'macOS ' + sh('/usr/bin/sw_vers', '-productVersion') + ' (' + sh('/usr/bin/sw_vers', '-buildVersion') + ')',
                      'model ' + sh('/usr/sbin/sysctl', '-n', 'hw.model'), 'chip ' + sh('/usr/sbin/sysctl', '-n', 'machdep.cpu.brand_string'),
                      'arch ' + sh('/usr/bin/uname', '-m') + (' (Rosetta)' if sh('/usr/sbin/sysctl', '-in', 'sysctl.proc_translated') == '1' else ''),
                      'memory ' + sh('/usr/sbin/sysctl', '-n', 'hw.memsize'), ''])


def main():
    # exactly what the Send logs button passes, so a mistyped or unknown option never sends anything
    if len(sys.argv) != 4 or sys.argv[1].startswith('-'): print('FAILED: usage: sendlogs.py <app version> <notes> <contact>'); return 2
    version, notes, contact = sys.argv[1:4]
    fs = files()
    if not fs: print('FAILED: there are no DAISY logs yet. Convert something first, then send.'); return 1
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('daisy-logs/system.txt', scrub(system(version)))
        for p, name in fs:
            try: z.writestr('daisy-logs/' + name, scrub(tail(p)))
            except OSError: pass
    data = buf.getvalue()
    meta = base64.urlsafe_b64encode(json.dumps({'consent': True, 'notes': scrub(notes)[:4000], 'contact': contact[:200],
                                                'batch': 'daisy-' + re.sub(r'[^0-9A-Za-z]', '-', version)[:30]}).encode()).decode().rstrip('=')
    tmp = os.path.join(D, 'daisy-logs.zip')
    with open(tmp, 'wb') as f: f.write(data)
    r = subprocess.run(['/usr/bin/curl', '-sS', '--max-time', '120', '-X', 'POST', '--data-binary', '@' + tmp,
                        '-H', 'Content-Type: application/octet-stream', '-H', 'X-File-Name: daisy-logs.zip', '-H', 'X-Meta: ' + meta, URL],
                       capture_output=True, text=True)
    try: j = json.loads(r.stdout)
    except ValueError: j = {}
    if r.returncode == 0 and j.get('ok') and j.get('id'):
        os.remove(tmp); print('SENT ' + j['id']); return 0
    why = j.get('error') or (r.stderr.strip().splitlines() or ['no answer from the server'])[-1]
    keep = os.path.join(HOME, 'Desktop', time.strftime('DAISY logs %Y-%m-%d %H.%M.zip'))
    try: os.replace(tmp, keep)
    except OSError: keep = tmp
    print(f'SAVED {keep}: {why}'); return 0


if __name__ == '__main__':
    sys.exit(main())
