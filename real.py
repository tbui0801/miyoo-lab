"""real.py: miyoo-lab real ...: the same runs on a real Miyoo with wifi, over SSH. Onion has the SSH server (Apps > Tweaks >
Network). onmiyoo/ is the app that stays on the card and does the work there. Games are run from MiyooLab/ on the card, never
from App/, so the installed ones and their saves are not touched."""
import contextlib, fcntl, hashlib, io, json, os, re, shlex, shutil, signal, subprocess, sys, tarfile, tempfile, time

HERE = os.path.dirname(os.path.realpath(__file__))
CARD, TMP = '/mnt/SDCARD', '/tmp/miyoo-lab'
LAB = CARD + '/MiyooLab'
AGENT = CARD + '/App/MiyooLab'
BOOT = CARD + '/.tmp_update/startup/miyoo-lab.sh'
CONFIG = os.path.join(os.path.expanduser(os.environ.get('XDG_CONFIG_HOME', '~/.config')), 'miyoo-lab')


AWAY = 180  # seconds without a connection before a run is given up


class Problem(Exception):
    pass


class Away(Problem):
    """No connection."""


class Miyoo:
    def __init__(self, host):
        saved = os.path.join(CONFIG, 'host')
        self.host = host or os.environ.get('MIYOO_HOST') or (open(saved).read().strip() if os.path.exists(saved) else '')
        if not self.host:
            raise Problem('which Miyoo? --host <its IP address> (Onion shows it in Apps > Tweaks > Network)')
        if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9.:-]*', self.host):
            raise Problem('"%s" is not an address' % self.host)
        os.makedirs(CONFIG, exist_ok=True)
        self.tmp = tempfile.mkdtemp(prefix='ml-', dir='/tmp')  # a short path: the shared connection's socket goes here
        ask = os.path.join(self.tmp, 'ask')
        with open(ask, 'w') as f:
            f.write('#!/bin/sh\nprintf "%s\\n" "$MIYOO_PASSWORD"\n')
        os.chmod(ask, 0o700)
        self.env = dict(os.environ, SSH_ASKPASS=ask, SSH_ASKPASS_REQUIRE='force', DISPLAY=os.environ.get('DISPLAY', ':0'))
        self.env.setdefault('MIYOO_PASSWORD', 'onion')  # Onion's own
        self.ssh = ['ssh', '-o', 'StrictHostKeyChecking=accept-new', '-o', 'UserKnownHostsFile=' + os.path.join(CONFIG, 'known_hosts'),
                    '-o', 'NumberOfPasswordPrompts=1', '-o', 'ConnectTimeout=10', '-o', 'ServerAliveInterval=10', '-o', 'LogLevel=ERROR',
                    '-o', 'ControlMaster=auto', '-o', 'ControlPath=' + os.path.join(self.tmp, 's'), '-o', 'ControlPersist=60', 'onion@' + self.host]
        self.do('true')
        with open(saved, 'w') as f:
            f.write(self.host + '\n')

    def do(self, command, data=None, ok=(0,), timeout=600):
        """Runs a command there; gives what it printed, as bytes."""
        try:
            r = subprocess.run(self.ssh + [command], input=data if data is not None else b'', capture_output=True, env=self.env, timeout=timeout)
        except subprocess.TimeoutExpired:
            raise Away('the Miyoo stopped answering')
        if r.returncode == 255:
            raise Away('no connection to %s: %s\nIs it awake, on this wifi, with SSH on (Apps > Tweaks > Network)? '
                          'A password of your own goes in MIYOO_PASSWORD.' % (self.host, r.stderr.decode(errors='replace').strip()))
        if r.returncode not in ok:
            raise Problem('on the Miyoo: %s' % (r.stderr or r.stdout).decode(errors='replace').strip()[-800:])
        return r.stdout

    def close(self):
        subprocess.run(self.ssh[:-1] + ['-O', 'exit', self.ssh[-1]], capture_output=True, env=self.env)
        shutil.rmtree(self.tmp, ignore_errors=True)

    def send(self, folder, to):
        """Makes the folder there like the one here: only files that differ travel, and files only there stay."""
        mine = {}
        for d, _, names in os.walk(folder):
            for n in names:
                p = os.path.join(d, n)
                if n != '.DS_Store' and not n.startswith('._') and os.path.isfile(p):
                    mine[os.path.relpath(p, folder)] = p
        there = {}
        for l in self.do('mkdir -p %s && cd %s && find . -type f -exec md5sum {} +' % ((shlex.quote(to),) * 2)).decode(errors='replace').splitlines():
            m = re.match(r'([0-9a-f]{32})\s+\*?\./(.+)', l)
            if m:
                there[m[2]] = m[1]
        new = [n for n, p in sorted(mine.items()) if there.get(n) != md5(p)]
        if new:
            size = sum(os.path.getsize(mine[n]) for n in new)
            free = int(self.do("df -k %s | tail -1 | awk '{print $4}'" % CARD).split()[0]) * 1024
            if size > free - (50 << 20):
                raise Problem('not enough room on the card')
            b = io.BytesIO()
            with tarfile.open(fileobj=b, mode='w', format=tarfile.GNU_FORMAT) as t:
                for n in new:
                    t.add(mine[n], n, recursive=False)
            print('sending %d file%s, %.1f MB' % (len(new), '' if len(new) == 1 else 's', size / 1e6), flush=True)
            self.do('cd %s && tar xf - && sync' % shlex.quote(to), b.getvalue(), timeout=1800)

    def waiting(self):
        return self.do('[ -f %s/pid ] && kill -0 "$(cat %s/pid)" 2>/dev/null && [ ! -f %s/job ] && echo yes; true' % (TMP, TMP, TMP)).strip() == b'yes'


@contextlib.contextmanager
def turn(host, what):
    """One at a time on each Miyoo, first come first served, between all the miyoo-lab commands of this computer's user. The
    tickets keep the order; the lock, which the system frees when a program ends in any way, keeps two from going at once."""
    d = os.path.join(CONFIG, 'queue-' + re.sub(r'[^A-Za-z0-9.-]', '_', host))
    os.makedirs(d, exist_ok=True)
    mine = '%020d-%d' % (time.time_ns(), os.getpid())
    with open(os.path.join(d, mine + '.new'), 'w') as f:
        f.write(what)
    os.rename(f.name, os.path.join(d, mine))
    awake = None
    if sys.platform == 'darwin':  # a Mac that falls asleep would stretch the run
        awake = subprocess.Popen(['caffeinate', '-i', '-w', str(os.getpid())], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    said = None
    lock = open(os.path.join(d, 'lock'), 'w')
    try:
        while True:
            ahead = [n for n in sorted(os.listdir(d)) if re.fullmatch(r'\d{20}-\d+', n) and n < mine and lives(d, n)]
            if not ahead:
                try:
                    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
                    break
                except OSError:
                    pass
            if ahead != said:
                said = ahead
                names = []
                for n in ahead:
                    try:
                        names.append(open(os.path.join(d, n)).read())
                    except OSError:
                        pass
                print('waiting for the Miyoo; before this one: ' + (', '.join(names) or 'another run'), flush=True)
            time.sleep(1)
        yield
    finally:
        with contextlib.suppress(OSError):
            os.remove(os.path.join(d, mine))
        lock.close()
        if awake:
            awake.terminate(); awake.wait()


def lives(d, ticket):
    try:
        os.kill(int(ticket.split('-')[1]), 0)
        return True
    except PermissionError:
        return True
    except ProcessLookupError:
        with contextlib.suppress(OSError):
            os.remove(os.path.join(d, ticket))
        return False


def md5(path):
    h = hashlib.md5()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def setup(m, stay=None):
    r = subprocess.run([os.path.join(HERE, 'kit', 'build.sh'), os.path.join(HERE, 'onmiyoo'), 'MiyooLab'], capture_output=True, text=True)
    if r.returncode:
        raise Problem('could not build the Miyoo Lab app (is Docker running?):\n' + (r.stdout + r.stderr)[-1500:])
    app = os.path.join(HERE, 'onmiyoo', 'build', 'App', 'MiyooLab')
    shutil.copy(os.path.join(HERE, 'onmiyoo', 'launch.sh'), app)
    m.send(app, AGENT)
    if stay:
        # Onion runs startup/*.sh when it starts, and waits for them. This one goes on beside it until the menu is up, then does what
        # the menu does to open an app: leaves the command and ends. So Onion's setting against resuming games does not matter.
        m.do("""mkdir -p %s && : > %s/stay && cat > %s <<'END' && sync
#!/bin/sh
# Opens Miyoo Lab when the Miyoo starts. From miyoo-lab real setup --stay; --no-stay takes it away.
app=%s
[ -f $app/stay ] && [ -f $app/launch.sh ] || exit 0
# a game that Onion resumes goes first
[ -f /mnt/SDCARD/.tmp_update/cmd_to_run.sh ] && [ ! -f /mnt/SDCARD/.tmp_update/config/.noAutoStart ] && exit 0
(
    i=0
    while ! pgrep MainUI > /dev/null; do
        i=$((i + 1)); [ $i -gt 120 ] && exit 0
        sleep 1
    done
    sleep 3
    echo "cd $app; chmod a+x ./launch.sh; LD_PRELOAD=/mnt/SDCARD/miyoo/app/../lib/libpadsp.so ./launch.sh" > /tmp/cmd_to_run.sh
    chmod a+x /tmp/cmd_to_run.sh
    killall MainUI
) > /dev/null 2>&1 &
exit 0
END""" % (os.path.dirname(BOOT), AGENT, BOOT, AGENT))
        print('It stays open until B is pressed, and opens by itself when the Miyoo starts.')
    elif stay is False:
        m.do('rm -f %s %s/stay && sync' % (BOOT, AGENT))
        print('It no longer opens by itself, and leaves after half an hour without work.')
    print('Miyoo Lab is on the card. On the Miyoo: open Apps > Miyoo Lab, and leave it there.')


def info(m):
    t = m.do('echo "model=$(cat /tmp/deviceModel 2>/dev/null)"; echo "onion=$(cat %s/.tmp_update/onionVersion/version.txt 2>/dev/null)"; '
             'echo "memory=$(grep MemAvailable /proc/meminfo 2>/dev/null | tr -dc 0-9)"; echo "card=$(df -k %s | tail -1 | awk \'{print $4}\')"; '
             '[ -x %s/game ] && echo app=yes; [ -f %s/stay ] && echo stay=yes; true' % (CARD, CARD, AGENT, AGENT)).decode(errors='replace')
    v = dict(l.split('=', 1) for l in t.splitlines() if '=' in l)
    names = {'283': 'Miyoo Mini', '285': 'Miyoo Mini Flip', '354': 'Miyoo Mini Plus'}
    print('%s, Onion %s' % (names.get(v['model'], 'model ' + (v['model'] or 'unknown')), v['onion'] or 'not found'))
    print('free memory %d MB, free on the card %.1f GB' % (int(v['memory'] or 0) // 1024, int(v['card'] or 0) / 1048576))
    print('Miyoo Lab app: ' + ('open and waiting' if m.waiting() else 'installed; open it with Apps > Miyoo Lab' if 'app' in v else 'not there yet: miyoo-lab real setup') + ('; opens by itself' if 'stay' in v else ''))


def screen(m):
    d = m.do('[ -x %s/game ] || { echo "no Miyoo Lab app yet: miyoo-lab real setup" >&2; exit 3; }; %s/game shot' % (AGENT, AGENT))
    if d[:2] != b'P6':
        raise Problem('no picture came back')
    return d


def remove(m):
    m.do('rm -rf %s %s %s && rm -f %s' % (AGENT, LAB, TMP, BOOT))
    print('Miyoo Lab and the games it was sent are off the card.')


def run(m, app_dir, script, env, seconds, fresh, stop_check=None):
    """Sends the app's folder, runs it with the script (miyoo-lab's plain steps); gives stats, log and pictures (name: ppm)."""
    name = os.path.basename(app_dir)
    if not re.fullmatch(r'[A-Za-z0-9_-][A-Za-z0-9 ._-]*', name):
        raise Problem('the app\'s folder name may have letters, digits, spaces, . _ and - only: "%s"' % name)
    there = LAB + '/App/' + name
    if not m.waiting():
        print('On the Miyoo: open Apps > Miyoo Lab (not there? miyoo-lab real setup). Waiting for it ...', flush=True)
        until = time.time() + 300
        while not m.waiting():
            if time.time() > until:
                raise Problem('the Miyoo Lab app did not open')
            time.sleep(2)
    if fresh:
        m.do('rm -rf ' + shlex.quote(there))
    m.send(app_dir, there)
    b = io.BytesIO()
    with tarfile.open(fileobj=b, mode='w', format=tarfile.GNU_FORMAT) as t:
        for n, text in (('script', script), ('env', ''.join(e + '\n' for e in env)), ('job.new', '%s\n%d\n' % (name, seconds))):
            i = tarfile.TarInfo(n)
            i.size = len(text.encode())
            t.addfile(i, io.BytesIO(text.encode()))
    m.do('cd %s && rm -f done stop && tar xf - && mv job.new job' % TMP, b.getvalue())
    print('running on the Miyoo ...', flush=True)
    until, away, lost = time.time() + seconds + 60, None, 0
    try:
        while True:
            try:
                s = m.do('[ -f %s/done ] && echo done; [ -f %s/job ] && echo job; [ -f %s/pid ] && kill -0 "$(cat %s/pid)" 2>/dev/null && echo open; true' % ((TMP,) * 4),
                         timeout=30).split()
                away = None
            except Away:  # wifi that drops for a moment does not spoil a run; a Miyoo that restarts takes about a minute
                away = away or time.time()
                if time.time() - away > AWAY:
                    raise Problem('the Miyoo went away during the run and did not come back: it froze, or its wifi did. A frozen one needs a hand')
                time.sleep(3)
                continue
            if b'done' in s:
                break
            lost = lost + 1 if b'open' not in s or b'job' not in s else 0
            if lost == 3:
                raise Problem('the Miyoo restarted during the run, or the Miyoo Lab app was closed')
            if time.time() > until:
                raise Problem('the run did not come to an end')
            time.sleep(2)
    except KeyboardInterrupt:
        print('stopping it ...', flush=True)
        m.do(': > %s/stop' % TMP)
        raise
    files = {}
    with tarfile.open(fileobj=io.BytesIO(m.do('cd %s/out && tar cf - .' % LAB))) as t:
        for i in t:
            if i.isfile():
                files[os.path.basename(i.name)] = t.extractfile(i).read()
    if 'stats' not in files:
        raise Problem('the run left no results: ' + m.do('tail -5 %s/run.log' % AGENT).decode(errors='replace'))
    return json.loads(files['stats']), files.get('log.txt', b''), files.get('places', b'').decode(errors='replace'), {n[:-4]: d for n, d in files.items() if n.endswith('.ppm')}


def yields_near(path, at, reach=96):
    """Is there a yield, the processor's hint in a loop that waits for another thread, within so many bytes of this place in the file?"""
    try:
        with open(path, 'rb') as f:
            f.seek(max(0, at - reach) & ~3)
            b = f.read(2 * reach + 4)
    except OSError:
        return False
    return any(b[i:i + 4] == b'\x01\xf0\x20\xe3' for i in range(0, len(b) - 3, 4)) or any(b[i:i + 2] == b'\x10\xbf' for i in range(0, len(b) - 1, 2))


def places(text, app=None):
    """The list of where the game was, about once in a ms of processor time: by section, the waiting and the work, and the busiest spots.
    Waiting is a call of sched_yield, and the loop around it (code within 128 bytes of where that call returns to). So is a loop with the
    processor's own yield in it, if app, the folder with the port's files, is given. A loop that waits also
    asks for the time over and over: in a thread that waits a lot, reading the clock (the [vdso], and what calls it) is waiting too."""
    maps, yields, seen = [], [], []
    for l in text.splitlines():
        w = l.split()
        if l.startswith('map ') and len(w) >= 7:
            a, b = (int(x, 16) for x in w[1].split('-'))
            maps.append((a, b, int(w[3], 16), ' '.join(w[6:])))
        elif l.startswith('yield '):
            yields.append((int(w[1], 16), os.path.basename(w[2])))
        elif l.startswith('at '):
            seen.append((int(w[1]), w[2] == '1', w[3], int(w[4], 16), int(w[5], 16), int(w[6])))
    def where(pc):
        for a, b, off, name in maps:
            if a <= pc < b:
                return os.path.basename(name), pc - a + off
        return '?', pc
    def in_yield(pc):
        name, at = where(pc)
        # when it has many places to keep, the meter only keeps which 64 bytes it was in, and not who called (onmiyoo/main.c)
        return any(n == name and (y <= at < y + 32 or pc in rough and at < y + 32 and y < at + 64) for y, n in yields)
    rough = {s[3] for s in seen if s[4] == 0 and s[3] % 64 == 0}
    calls = {pc: in_yield(pc) for pc in {s[3] for s in seen}}
    loops = {s[4] & ~1 for s in seen if calls[s[3]] and s[4]}
    near = {pc: calls[pc] or any(-128 <= pc - l <= 128 for l in loops) for pc in calls}
    files = {n: os.path.join(d, n) for d, _, names in os.walk(app) for n in names} if app else {}
    for pc in calls:
        name, at = where(pc)
        if not near[pc] and name in files and yields_near(files[name], at):
            near[pc] = True
    asks = {lr & ~1 for _, _, _, pc, lr, _ in seen if where(pc)[0] == '[vdso]' and where(lr)[0].startswith('libc')}
    clock = {pc: where(pc)[0] == '[vdso]' or (where(pc)[0].startswith('libc') and any(-128 <= pc - l <= 64 for l in asks)) for pc in calls}
    whole, waits = {}, {}
    for k, _, tid, pc, _, n in seen:
        whole[k, tid] = whole.get((k, tid), 0) + n
        waits[k, tid] = waits.get((k, tid), 0) + n * near[pc]
    out = {}
    for k, system, tid, pc, lr, n in seen:
        o = out.setdefault(k, {'all': 0, 'waiting': 0, 'system': 0, 'threads': {}, 'spots': {}})
        o['all'] += n
        if near[pc] or (clock[pc] and waits[k, tid] > 0.05 * whole[k, tid]):
            o['waiting'] += n
            continue
        o['system'] += n * system
        o['threads'][tid] = o['threads'].get(tid, 0) + n
        name, at = where(pc)
        spot = '%s+0x%x%s' % (name, at & ~63, ' (system)' if system else '')
        o['spots'][spot] = o['spots'].get(spot, 0) + n
    return out


def report(st, sections, shots, got, may_quit, seconds, spots='', app=None):
    """report.json, in the shape the container's runs have."""
    problems, notes, how = [], [], st['how']
    sig = st['signal'] or (st['status'] - 128 if st['status'] > 128 else 0)
    if how == 'script':
        ended = 'ran to the end of the script'
    elif how == 'poweroff':
        ended = 'quit at the power off'
    elif how == 'deaf':
        ended = 'did not quit at the power off'
        problems.append('it did not quit within 5 s of the power off: Onion would have killed it')
    elif how == 'time':
        ended = 'still running after %d s (stopped)' % seconds
        problems.append('the script did not finish in %d s; --time gives it longer' % seconds)
    elif how == 'stopped':
        ended = 'stopped by hand'
        problems.append('it was stopped before the script was through')
    elif sig:
        ended = 'stopped by signal %d (%s)' % (sig, signal.Signals(sig).name if sig in signal.Signals._value2member_map_ else '?')
        problems.append('it crashed: ' + ended)
    else:
        ended = 'quit by itself, code %d' % st['status']
        if st['status'] or not may_quit:
            problems.append('it quit with code %d' % st['status'] if st['status'] else 'it quit before the script was through')
    missing = [s for s in shots if s not in got]
    if missing:
        problems.append('pictures not taken: ' + ', '.join(missing))
    names, speed, work, at = ['(start)'] + sections, {}, {}, places(spots, app)
    flips = st['saw_pictures']
    ran = sum(s.get('cpu_ms', 0) for s in st['sections'])
    mhz = sum(s.get('cycles', 0) for s in st['sections']) / ran / 1000 if ran > 500 else 0
    if mhz > 1260:
        notes.append('the processor ran at about %d MHz, not the usual 1200: the port raises it. Give --speed runs --mhz %d' % ((round(mhz / 50) * 50,) * 2))
    if not flips:
        notes.append('it does not turn screen pages: its pictures a second are how often a few dots of the screen changed, so a still picture is not counted')
    for s in st['sections']:
        n = s['pictures'] if flips else s.get('changes', 0)
        if s['ms'] >= 500 and n and s.get('cpu_ms'):
            work[names[s['n']]] = {k: round(v, d) for k, v, d in (
                ('pictures', n, 0), ('ms', max(s['busiest_ms'], s['cpu_ms'] / 2) / n, 2), ('cpu_ms', s['cpu_ms'] / n, 2), ('instructions', s['instructions'] / n / 1e6, 3),
                ('cycles', s['cycles'] / n / 1e6, 3), ('cycles_own', s['cycles_own'] / n / 1e6, 3), ('l2_misses', s['l2_misses'] / n, 0), ('wrong_branches', s['wrong_branches'] / n, 0))}
            p = at.get(s['n'])
            if p and p['all'] >= 50: # the share that was work, of the time as the system counted it
                each, w = s['cpu_ms'] / n / p['all'], work[names[s['n']]]
                most = max(p['threads'].values(), default=0)
                total = sum(p['threads'].values())
                w.update(ms=round(max(most, total / 2) * each, 2), work_ms=round(total * each, 2), waiting_ms=round(p['waiting'] * each, 2), system_ms=round(p['system'] * each, 2),
                         spots={k: round(100 * v / total, 1) for k, v in sorted(p['spots'].items(), key=lambda x: -x[1])[:12]})
        if not flips and s['ms'] >= 500 and n:
            speed[names[s['n']]] = {'pictures': n, 'seconds': round(s['ms'] / 1000, 1), 'a_second': round(n * 1000 / s['ms'], 1), 'slowest_second': None, 'longest_ms': None}
        elif flips and s['ms'] >= 500:
            speed[names[s['n']]] = {'pictures': s['pictures'], 'seconds': round(s['ms'] / 1000, 1), 'a_second': round(s['pictures'] * 1000 / s['ms'], 1),
                                    'slowest_second': s['slowest_second'] if s['slowest_second'] >= 0 else None, 'longest_ms': s['longest_ms']}
    return {'device': 'a real Miyoo', 'ended': ended, 'problems': problems, 'notes': notes, 'seconds': round(st['ms'] / 1000, 1), 'pictures': got,
            'stats': {'real_speed': speed, 'real_work': work, 'starting_ms': st['starting_ms'], 'free_kb': st['free_kb'], 'least_free_kb': st['least_free_kb']}}


def against(good, rep):
    """What got worse since the good run, as sentences. The limits are wider than two runs of one build differ."""
    a, b, out = good['stats'], rep['stats'], []
    for n, old in a['real_speed'].items():
        new = b['real_speed'].get(n)
        if new is None:
            out.append('%s: not measured this time' % n)
            continue
        if new['a_second'] < old['a_second'] * 0.95 - 0.3:
            out.append('%s: %.1f pictures a second, it was %.1f' % (n, new['a_second'], old['a_second']))
        x, y = old['slowest_second'], new['slowest_second']
        if x is not None and y is not None and y < x * 0.85 - 1:
            out.append('%s: %.1f pictures in the slowest second, it was %.1f' % (n, y, x))
        if None not in (new['longest_ms'], old['longest_ms']) and new['longest_ms'] > old['longest_ms'] * 1.5 + 50:
            out.append('%s: a wait of %d ms, the longest was %d' % (n, new['longest_ms'], old['longest_ms']))
    if a['least_free_kb'] > 0 and b['least_free_kb'] < a['least_free_kb'] - 8192:
        out.append('memory: %d MB free at the least, it was %d' % (b['least_free_kb'] // 1024, a['least_free_kb'] // 1024))
    return out


def show(rep):
    st = rep['stats']
    print('%s  %s' % ('FAIL' if rep['problems'] else 'PASS', rep['device']))
    print('      %s, after %s s' % (rep['ended'], rep['seconds']))
    if st['real_speed']:
        print('      measured:                          pictures a second   slowest second   longest wait')
        for n, w in st['real_speed'].items():
            low = '-' if w['slowest_second'] is None else '%.1f' % w['slowest_second']
            print('        %-34s %15.1f %16s %14s' % (n, w['a_second'], low, '-' if w['longest_ms'] is None else '%d ms' % w['longest_ms']))
    if st.get('real_work'):
        print('      work a picture:                    ms    of all threads   the system\'s part   waiting, left out')
        for n, w in st['real_work'].items():
            if 'work_ms' in w:
                print('        %-26s %10.1f %14.1f ms %17.1f ms %15.1f ms' % (n, w['ms'], w['work_ms'], w['system_ms'], w['waiting_ms']))
    if st['free_kb'] > 0:
        print('      memory: %d MB free before, %d MB at the least' % (st['free_kb'] // 1024, st['least_free_kb'] // 1024))
    for p in rep['problems']:
        print('      problem: ' + p)
    for n in rep['notes']:
        print('      note: ' + n)
