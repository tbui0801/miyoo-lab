#!/usr/bin/env python3
"""tests/run.py [names]: the lab tests itself with a small ARM program (tests/hello.c, built into the image)."""
import concurrent.futures, json, os, shutil, struct, subprocess, sys, tempfile, time, zlib

HERE = os.path.dirname(os.path.realpath(__file__))
LAB = os.path.join(os.path.dirname(HERE), 'miyoo-lab')
T = tempfile.mkdtemp(prefix='test-', dir=os.path.dirname(HERE))  # in the repository's folder, which Docker can see


def pixels(path):
    d = open(path, 'rb').read()
    i, z, w, h = 8, b'', 0, 0
    while i < len(d):
        n, t = struct.unpack('>I4s', d[i:i + 8])
        if t == b'IHDR':
            w, h = struct.unpack('>II', d[i + 8:i + 16])
        if t == b'IDAT':
            z += d[i + 8:i + 8 + n]
        i += 12 + n
    raw = zlib.decompress(z)
    return w, h, lambda x, y: tuple(raw[y * (w * 3 + 1) + 1 + x * 3:][:3])


def square(p):  # the moving square: its left edge and top, and its colour
    w, h, at = p
    for y in range(0, h, 4):
        for x in range(0, w, 4):
            if at(x, y) in ((255, 255, 255), (0, 255, 0)):
                return x, y, at(x, y)


def app(name, arg='', launch=None):
    d = os.path.join(T, name)
    os.makedirs(d)
    shutil.copy(os.path.join(T, 'hello'), d)
    open(d + '/launch.sh', 'w').write(launch or '#!/bin/sh\ncd "$(dirname "$0")"\nunset LD_PRELOAD\nexport SDL_VIDEODRIVER=mmiyoo SDL_AUDIODRIVER=dsp\nmkdir -p data\necho "model $(cat /tmp/deviceModel)"\nexec ./hello %s\n' % arg)
    return d


def run(name, folder, script, *more):
    s = os.path.join(T, name + '.txt')
    open(s, 'w').write(script)
    out = os.path.join(T, 'out-' + name)
    r = subprocess.run([sys.executable, LAB, 'run', folder, '--script', s, '--out', out, '--time', '40', *more], capture_output=True, text=True)
    reps = {}
    if os.path.isdir(out):
        for d in os.listdir(out):
            if os.path.exists(os.path.join(out, d, 'report.json')):
                reps[d] = json.load(open(os.path.join(out, d, 'report.json')))
    return r, out, reps


def t_buttons():
    r, out, reps = run('buttons', app('buttons'), 'wait 500ms\nshot start\nhold RIGHT 500ms\nshot right\npress A\nwait 300ms\nshot green\nrelease A\nwait 300ms\nshot white\n')
    p = {n: pixels('%s/mini-plus/%s.png' % (out, n)) for n in ('start', 'right', 'green', 'white')}
    s = {n: square(v) for n, v in p.items()}
    assert r.returncode == 0, r.stdout + r.stderr
    assert p['start'][:2] == (640, 480) and p['start'][2](5, 5) == (255, 0, 0), 'the picture is not the right way up'
    assert s['right'][0] > s['start'][0] + 20 and s['right'][1] == s['start'][1], s
    assert s['green'][2] == (0, 255, 0) and s['white'][2] == (255, 255, 255), s
    st = reps['mini-plus']['stats']
    assert st['sound_rate'] == 48000 and st['sound_peak'] == 8000, st
    assert os.path.getsize(out + '/mini-plus/sound.wav') > 100000
    assert 'model 354' in open(out + '/mini-plus/log.txt').read()


def t_flip():
    f = app('flip')
    open(f + '/full_resolution', 'w').close()
    r, out, reps = run('flip', f, 'wait 500ms\nshot a\n', '--device', 'mini,mini-flip')
    assert r.returncode == 0, r.stdout + r.stderr
    assert pixels(out + '/mini/a.png')[:2] == (640, 480) and pixels(out + '/mini-flip/a.png')[:2] == (752, 560)


def t_crash():
    r, out, reps = run('crash', app('crash', 'crash'), 'wait 500ms\ntap B\nwait 2s\nshot never\n')
    assert r.returncode == 1 and 'SIGSEGV' in r.stdout and 'never' in r.stdout, r.stdout + r.stderr


def t_poweroff():
    r, out, reps = run('poweroff', app('poweroff'), 'wait 500ms\npoweroff\n')
    assert r.returncode == 0 and 'code 0' in r.stdout, r.stdout + r.stderr
    assert 'saved and quit' in open(out + '/mini-plus/log.txt').read()


def t_framebuffer():
    r, out, reps = run('fb', app('fb', 'fb'), 'wait 500ms\nshot a\n')
    assert r.returncode == 0, r.stdout + r.stderr
    assert pixels(out + '/mini-plus/a.png')[2](5, 5) == (255, 0, 0)


def t_quits():
    r, out, reps = run('quits', app('quits', launch='#!/bin/sh\necho no game here\nexit 4\n'), 'wait 1s\n')
    assert r.returncode == 1 and 'code 4' in r.stdout and 'never showed' in r.stdout, r.stdout + r.stderr


def t_untouched():
    f = app('untouched')
    before = sorted(os.listdir(f))
    r, out, reps = run('untouched', f, 'wait 300ms\n', '--keep')
    assert r.returncode == 0 and sorted(os.listdir(f)) == before, 'the port itself was changed'
    assert os.path.isdir(out + '/mini-plus/app/data')


def t_count():
    s = 'section idle\nwait 3s\nsection busy\npress A\nwait 3s\n'
    r, out, reps = run('count', app('count'), s, '--count')
    assert r.returncode == 0, r.stdout + r.stderr
    w = reps['mini-plus']['stats']['work']
    more = w['busy']['threads'][0] - w['idle']['threads'][0]
    assert abs(more - 2) < 0.02 and w['idle']['pictures'] > 10, w  # hello.c: 2 million more
    f = out + '/mini-plus/report.json'
    same = subprocess.run([sys.executable, LAB, 'compare', f, f, '--limit', '1'], capture_output=True, text=True)
    assert same.returncode == 0 and '+0.0%' in same.stdout, same.stdout + same.stderr
    rep = json.load(open(f))
    rep['stats']['work']['idle']['average'] *= 1.2
    json.dump(rep, open(out + '/heavier.json', 'w'))
    r = subprocess.run([sys.executable, LAB, 'compare', f, out + '/heavier.json', '--limit', '10'], capture_output=True, text=True)
    assert r.returncode == 1 and '+20.0%' in r.stdout and r.stdout.count('HEAVIER') == 1, r.stdout + r.stderr


def t_front():
    sys.path.insert(0, os.path.dirname(HERE))
    sys.dont_write_bytecode = True
    import front
    f = app('front')
    open(f + '/full_resolution', 'w').close()
    r, out, reps = run('front', f, 'wait 500ms\nshot idle\npress A\nwait 300ms\nshot held\nrelease A\n', '--device', 'all')
    assert r.returncode == 0 and set(reps) == set(front.MODELS), r.stdout + r.stderr
    for d, m in front.MODELS.items():
        colour = {}
        for n in ('idle', 'held'):
            w, h, px = front.read_png('%s/%s/%s.png' % (out, d, n))
            W, H, all_ = front.read_png('%s/%s/%s-front.png' % (out, d, n))
            x, y = front.corner(d, w)
            assert all(all_[((y + k) * W + x) * 3:((y + k) * W + x + w) * 3] == px[k * w * 3:(k + 1) * w * 3] for k in range(h)), d + ': the screen was changed'
            ax, ay = [round((v + s) * front.scale(d, w)) for v, s in zip(m['face']['A'], (front.SIDE + m['round'] * 0.75, front.TOP))]
            colour[n] = all_[(ay * W + ax) * 3:][:3]
        assert colour['idle'] == bytes(m['colours']['A']) != colour['held'], (d, colour)
    c = subprocess.run([sys.executable, LAB, 'front', out + '/mini-plus/held.png', '--device', 'mini-flip', '--held', 'a'], capture_output=True, text=True)
    assert c.returncode == 0, c.stderr  # a 640x480 picture on a 752x560 screen: stretched
    W, H, all_ = front.read_png(out + '/mini-plus/held-front.png')
    x, y = front.corner('mini-flip', 752)
    px = front.read_png(out + '/mini-plus/held.png')[2]
    assert [all_[((y + b) * W + x + a) * 3:][:3] for a, b in ((0, 0), (751, 559))] == [px[:3], px[-3:]]
    c = subprocess.run([sys.executable, LAB, 'front', out + '/mini-flip/held.png'], capture_output=True, text=True)
    assert c.returncode == 1 and '752x560' in c.stderr, 'a picture too big for a Mini Plus'


def starter(name, script, *more):
    f = os.path.join(T, 'src-' + name)
    shutil.copytree(os.path.join(os.path.dirname(HERE), 'starters', name), f, ignore=shutil.ignore_patterns('build'))
    b = subprocess.run([os.path.join(os.path.dirname(HERE), 'kit', 'build.sh'), f, name], capture_output=True, text=True)
    assert b.returncode == 0 and 'warning' not in b.stdout + b.stderr, b.stdout + b.stderr
    return run(name, f + '/build', script, '--keep', *more)


def colours(p):
    w, h, at = p
    return {at(x, y) for y in range(0, h, 8) for x in range(0, w, 8)}


def t_starter_2d():
    r, out, reps = starter('game2d', 'wait 1s\nshot start\nhold RIGHT 1s\nshot later\npoweroff\n')
    assert r.returncode == 0 and 'code 0' in r.stdout, r.stdout + r.stderr
    p = [pixels('%s/mini-plus/%s.png' % (out, n)) for n in ('start', 'later')]
    assert p[0][2](5, 475) == (0x8a, 0x5a, 0x3a) or p[0][2](5, 475) == (0x6e, 0x45, 0x2b), 'no ground at the bottom: %s' % (p[0][2](5, 475),)
    assert [p[0][2](x, 370) for x in range(0, 640, 2)] != [p[1][2](x, 370) for x in range(0, 640, 2)], 'the fox did not run'
    assert reps['mini-plus']['stats']['sound_peak'] > 2000


def t_starter_3d():
    r, out, reps = starter('game3d', 'wait 1s\nshot start\nhold LEFT 700ms\nshot turned\npoweroff\n', '--device', 'mini-plus,mini')
    assert r.returncode == 0, r.stdout + r.stderr
    a, b = [pixels('%s/mini-plus/%s.png' % (out, n)) for n in ('start', 'turned')]
    assert a[2](630, 40) == (0xA8, 0xD4, 0xF0), 'no sky at the top'
    assert len(colours(a)) > 300, len(colours(a))
    assert sum(a[2](x, 300) != b[2](x, 300) for x in range(0, 640, 4)) > 40, 'it did not turn'
    fine = lambda x0, x1, y0, y1: sum(len({a[2](x + i, y + j) for i in (0, 1) for j in (0, 1)}) > 1 for y in range(y0, y1, 2) for x in range(x0, x1, 2))
    assert fine(16, 200, 16, 42) > 50 and fine(100, 500, 200, 400) == 0, 'the text should be finer than the world: %d, %d' % (fine(16, 200, 16, 42), fine(100, 500, 200, 400))


def t_starter_pixels():
    r, out, reps = starter('pixels', 'wait 300ms\nsection rings\nwait 2s\nshot a\n', '--speed')
    assert r.returncode == 0, r.stdout + r.stderr
    s = reps['mini-plus']['stats']['speed']['rings']
    assert 0.5 < s['average_ms'] < 6 and s['pictures'] > 20, s


def t_real_app():
    """onmiyoo/: the waiting screen shows, and B leaves it."""
    f = os.path.join(T, 'src-lab')
    shutil.copytree(os.path.join(os.path.dirname(HERE), 'onmiyoo'), f, ignore=shutil.ignore_patterns('build'))
    b = subprocess.run([os.path.join(os.path.dirname(HERE), 'kit', 'build.sh'), f, 'MiyooLab'], capture_output=True, text=True)
    assert b.returncode == 0 and 'warning' not in b.stdout + b.stderr, b.stdout + b.stderr
    shutil.copy(f + '/launch.sh', f + '/build/App/MiyooLab/')
    r, out, reps = run('realapp', f + '/build', 'wait 1s\nshot waiting\ntap B\nwait 5s\n')
    assert (0xFF, 0xFF, 0xFF) in colours(pixels(out + '/mini-plus/waiting.png')), 'no text on the waiting screen'
    assert 'quit by itself, code 0' in r.stdout, r.stdout + r.stderr


def t_real():
    """miyoo-lab real, with a stand-in for ssh: the commands run here, on a pretend card, and a small script is the Miyoo's app."""
    card, tmp, bin_ = [os.path.join(T, 'real-' + n) for n in ('card', 'tmp', 'bin')]
    os.makedirs(card + '/App/MiyooLab'); os.makedirs(tmp); os.makedirs(bin_)
    open(bin_ + '/ssh', 'w').write("""#!/usr/bin/env python3
import os, subprocess, sys
if '-O' in sys.argv: sys.exit(0)
c = sys.argv[-1].replace('/mnt/SDCARD', os.environ['FAKE_CARD']).replace('/tmp/miyoo-lab', os.environ['FAKE_TMP'])
sys.exit(subprocess.run(['sh', '-c', c]).returncode)
""")
    open(bin_ + '/md5sum', 'w').write("""#!/usr/bin/env python3
import hashlib, sys
for p in sys.argv[1:]: print(hashlib.md5(open(p, 'rb').read()).hexdigest() + '  ' + p)
""")
    open(T + '/miyoo.py', 'w').write("""
import json, os, struct, sys, time
card, tmp = sys.argv[1:]
open(tmp + '/pid', 'w').write(str(os.getpid()))
while True:
    time.sleep(.05)
    if not os.path.exists(tmp + '/job'): continue
    name, seconds = open(tmp + '/job').read().split('\\n')[:2]
    app, out = card + '/MiyooLab/App/' + name, card + '/MiyooLab/out'
    os.makedirs(out, exist_ok=True)
    script, how = open(tmp + '/script').read(), open(app + '/how').read()
    open(out + '/log.txt', 'w').write(open(tmp + '/env').read() + script)
    if how == 'restart':
        os.remove(tmp + '/job'); continue
    time.sleep(1)
    if 'shot a' in script: open(out + '/a.ppm', 'wb').write(b'P6\\n2 1\\n255\\n' + bytes((1, 2, 3, 4, 5, 6)))
    json.dump({'how': how, 'status': 139 if how == 'quit' else -1, 'signal': 0, 'ms': 5000, 'starting_ms': 900, 'saw_pictures': 1, 'free_kb': 70000, 'least_free_kb': 50000,
               'sections': [{'n': 1, 'pictures': int(open(app + '/speed').read()) * 2 if os.path.exists(app + '/speed') else 60, 'ms': 2000, 'longest_ms': 70, 'slowest_second': 28.5}]}, open(out + '/stats', 'w'))
    os.remove(tmp + '/job'); open(tmp + '/done', 'w').close()
""")
    for n in ('ssh', 'md5sum'):
        os.chmod(bin_ + '/' + n, 0o755)
    env = dict(os.environ, PATH=bin_ + ':' + os.environ['PATH'], FAKE_CARD=card, FAKE_TMP=tmp, XDG_CONFIG_HOME=T + '/config', MIYOO_HOST='pretend')
    a = app('My Game')
    open(a + '/how', 'w').write('script')
    s = T + '/real.txt'
    open(s, 'w').write('section fight\ntap A\nshot a\n')
    go = lambda *w: subprocess.run([sys.executable, LAB, 'real', *w], capture_output=True, text=True, env=env, cwd=T)
    p = subprocess.Popen([sys.executable, T + '/miyoo.py', card, tmp])
    try:
        r = go('run', a, '--script', s, '--env', 'X=a b', '--out', T + '/real-out')
        assert r.returncode == 0 and 'PASS' in r.stdout and 'fight' in r.stdout and '28.5' in r.stdout and 'sending' in r.stdout, r.stdout + r.stderr
        assert pixels(T + '/real-out/real/a.png')[2](1, 0) == (4, 5, 6)
        log = open(T + '/real-out/real/log.txt').read()
        assert 'X=a b\n' in log and 'down 4' in log and 'section 1' in log, log
        there = card + '/MiyooLab/App/My Game'
        open(there + '/save', 'w').write('mine')
        r = go('run', a, '--script', s, '--out', T + '/real-out')
        assert r.returncode == 0 and 'sending' not in r.stdout and os.path.exists(there + '/save'), 'sent again, or the save is gone: ' + r.stdout
        # the good run: made, met, missed, accepted
        good = ['run', a, '--script', s, '--out', T + '/real-out', '--good', T + '/good.json']
        r = go(*good)
        assert r.returncode == 0 and 'kept as the good run' in r.stdout, r.stdout + r.stderr
        open(a + '/speed', 'w').write('29')
        r = go(*good)
        assert r.returncode == 0 and 'as fast as the good run' in r.stdout, r.stdout + r.stderr
        open(a + '/speed', 'w').write('24')
        r = go(*good)
        assert r.returncode == 1 and '24.0 pictures a second, it was 30.0' in r.stdout, r.stdout + r.stderr
        r = go(*good, '--accept')
        assert r.returncode == 0 and json.load(open(T + '/good.json'))['stats']['real_speed']['fight']['a_second'] == 24, r.stdout + r.stderr
        open(T + '/real2.txt', 'w').write('section fight\nwait 1s\n')
        r = go('run', a, '--script', T + '/real2.txt', '--good', T + '/good.json')
        assert r.returncode == 1 and 'another script' in r.stderr, r.stderr
        # three at once take turns, and a ticket whose program is gone holds nobody up
        q = T + '/config/miyoo-lab/queue-pretend'
        open(q + '/' + '0' * 20 + '-999999', 'w').write('gone')
        three = [subprocess.Popen([sys.executable, LAB, 'real', 'run', a, '--script', s, '--out', T + '/q%d' % i], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=env, cwd=T)
                 for i in range(3)]
        said = [x.communicate(timeout=60)[0] for x in three]
        assert all(x.returncode == 0 for x in three) and sum('waiting for the Miyoo' in o for o in said) == 2, '\n'.join(said)
        assert os.listdir(q) == ['lock'], os.listdir(q)
        # a restart in the middle
        open(a + '/how', 'w').write('restart')
        r = go('run', a, '--script', s, '--out', T + '/real-out')
        assert r.returncode == 1 and 'restarted during the run' in r.stderr, r.stdout + r.stderr
        # opening by itself
        r = go('setup', '--stay')
        boot, cmd = card + '/.tmp_update/startup/miyoo-lab.sh', card + '/.tmp_update/cmd_to_run.sh'
        assert r.returncode == 0 and os.path.exists(card + '/App/MiyooLab/stay'), r.stdout + r.stderr
        text = open(boot).read()
        assert '/tmp/cmd_to_run.sh' in text
        open(boot, 'w').write(text.replace('/tmp/cmd_to_run.sh', T + '/cmd'))
        for n, w in (('pgrep', 'exit 0'), ('killall', 'echo "$1" > "$FAKE_TMP/killed"')):
            open(bin_ + '/' + n, 'w').write('#!/bin/sh\n' + w + '\n')
            os.chmod(bin_ + '/' + n, 0o755)
        open(cmd, 'w').write('a game')
        subprocess.run(['sh', boot], check=True, env=env)
        time.sleep(5)
        assert not os.path.exists(T + '/cmd'), 'took the place of a game to resume'
        os.makedirs(card + '/.tmp_update/config')
        open(card + '/.tmp_update/config/.noAutoStart', 'w').close()
        subprocess.run(['sh', boot], check=True, env=env)
        time.sleep(5)
        assert 'App/MiyooLab; chmod' in open(T + '/cmd').read() and open(tmp + '/killed').read() == 'MainUI\n'
        assert 'opens by itself' in go('info').stdout
        r = go('setup', '--no-stay')
        assert r.returncode == 0 and not os.path.exists(boot) and not os.path.exists(card + '/App/MiyooLab/stay'), r.stdout + r.stderr
        go('setup', '--stay')
        open(a + '/how', 'w').write('quit')
        r = go('run', a, '--script', s, '--out', T + '/real-out', '--fresh')
        assert r.returncode == 1 and 'SIGSEGV' in r.stdout and not os.path.exists(there + '/save'), r.stdout + r.stderr
        open(s, 'w').write('tap POWER\n')
        r = go('run', a, '--script', s)
        assert r.returncode == 1 and 'POWER' in r.stderr, r.stderr
        r = go('info')
        assert r.returncode == 0 and 'open and waiting' in r.stdout, r.stdout + r.stderr
        r = go('remove')
        assert r.returncode == 0 and not os.path.exists(card + '/MiyooLab') and not os.path.exists(card + '/App/MiyooLab') and not os.path.exists(boot) and os.path.exists(card + '/App'), r.stdout + r.stderr
    finally:
        p.kill(); p.wait()


def t_bad_scripts():
    for bad, say in (('tap Q\n', 'no button'), ('wait 5\n', 'not a time'), ('repeat 2\ntap A\n', 'without its end'), ('shot a\nshot a\n', 'one name'), ('jump\n', 'do not understand')):
        r, out, reps = run('bad', T, bad)
        assert r.returncode == 1 and say in r.stderr, (bad, r.stderr)


try:
    b = subprocess.run('docker run --rm --entrypoint cat miyoo-lab /opt/lab/hello', shell=True, capture_output=True)
    if b.returncode:
        sys.exit('no image: miyoo-lab build\n' + b.stderr.decode())
    open(T + '/hello', 'wb').write(b.stdout)
    os.chmod(T + '/hello', 0o755)
    tests = {k[2:]: v for k, v in list(globals().items()) if k.startswith('t_') and (not sys.argv[1:] or k[2:] in sys.argv[1:])}
    bad = 0
    with concurrent.futures.ThreadPoolExecutor(3) as pool:
        for n, j in {n: pool.submit(f) for n, f in tests.items()}.items():
            try:
                j.result()
                print('ok    ' + n)
            except Exception as e:
                bad += 1
                print('FAIL  %s: %s: %s' % (n, type(e).__name__, str(e)[:1500]))
    print('%d of %d passed' % (len(tests) - bad, len(tests)))
finally:
    shutil.rmtree(T, ignore_errors=True)
sys.exit(1 if bad else 0)
