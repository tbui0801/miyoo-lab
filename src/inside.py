"""inside.py: runs in the container. Sets up the device's files, checks the programs, starts launch.sh, writes the report."""
import json, os, re, signal, subprocess, sys, time

job = json.load(open('/lab/job.json'))
app, dev = job['app'], job['device']
full = os.path.exists(app + '/full_resolution') or dev['panel'] == [640, 480]
fb = dev['panel'] if full else [640, 480]
problems, notes = [], []

def put(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    open(path, 'w').write(text)

put('/tmp/deviceModel', str(dev['model']))
if dev['panel'] != [640, 480]:
    put('/tmp/new_res_available', '')
put('/customer/app/MainUI', '')
if dev['model'] == 354:
    put('/customer/app/axp_test', '')
with open('/lab/fb0', 'wb') as f:
    f.truncate(fb[0] * fb[1] * 4 * 3)
os.mkfifo('/lab/event0')

# ---- the programs: 32-bit ARM, a C library no newer than the device's, their libraries there
def is_arm(p):
    with open(p, 'rb') as f:
        h = f.read(20)
    return h[:4] == b'\x7fELF' and h[4] == 1 and h[18] == 40, h[:4] == b'\x7fELF'
have = {n for d in ('/sysroot/lib', '/sysroot/usr/lib') for n in os.listdir(d)}
elfs = []
for d, _, names in os.walk(app):
    for n in names:
        p = os.path.join(d, n)
        if os.path.islink(p) or not os.path.isfile(p):
            continue
        arm, elf = is_arm(p)
        if elf and not arm:
            problems.append('%s is not a 32-bit ARM program: it cannot start on a Miyoo Mini' % os.path.relpath(p, app))
        if arm:
            elfs.append(p)
            have.add(n)
for p in elfs:
    out = subprocess.run(['arm-linux-gnueabihf-objdump', '-p', p], capture_output=True, text=True).stdout
    vers = [tuple(map(int, v.split('.'))) for v in re.findall(r'GLIBC_([0-9.]+)', out)]
    if vers and max(vers) > (2, 28):
        problems.append('%s needs glibc %s; the Miyoo has 2.28' % (os.path.relpath(p, app), '.'.join(map(str, max(vers)))))
    for lib in re.findall(r'NEEDED\s+(\S+)', out):
        if lib not in have:
            notes.append('%s wants %s, which is neither in the app nor in the lab' % (os.path.relpath(p, app), lib))

env = dict(os.environ, LAB_FB='%dx%d' % tuple(fb), LAB_ROTATE='1' if job['rotate'] else '0', HOME='/root')
env.update(job['env'])
if job['count']:
    env['LAB_COUNT'] = '2' if job.get('speed') else '1'
if job.get('mhz'):
    env['LAB_MHZ'] = str(job['mhz'])
if job.get('slow'):
    env['LAB_SLOW'] = str(job['slow'])
log = open('/lab/log.txt', 'wb')
t0 = time.time()
p = subprocess.Popen(['/bin/sh', app + '/launch.sh'], cwd=app, env=env, stdout=log, stderr=log, start_new_session=True)
timed_out = False

def memory():
    """MB in use by the port's programs: what they wrote, not the parts of files they read (the system drops those when it needs room).
    qemu keeps the port's own memory below 4 GB, and what qemu needs itself above."""
    kb = 0
    for d in os.listdir('/proc'):
        try:
            if not d.isdigit() or 'qemu' not in os.readlink('/proc/%s/exe' % d):
                continue
            low = shared = False
            for l in open('/proc/%s/smaps' % d):
                w = l.split()
                if not w[0].endswith(':'):
                    low, shared = int(w[0].split('-')[0], 16) < 1 << 32, len(w) > 5 and w[5].startswith(('/memfd:', '/dev/shm/', '/dev/zero'))
                elif low and w[0] == ('Rss:' if shared else 'Anonymous:'):
                    kb += int(w[1])
        except (OSError, ValueError):
            pass  # it has just ended
    return kb / 1024
most, looked = 0, 0
while p.poll() is None:
    if time.time() - looked > 1:
        most, looked = max(most, memory()), time.time()
    if time.time() - t0 > job['time']:
        timed_out = True
        os.killpg(p.pid, signal.SIGKILL)
        p.wait()
        break
    time.sleep(0.05)
rc = p.returncode
sig = -rc if rc < 0 else rc - 128 if rc > 128 else 0
done = os.path.exists('/lab/done')
try:
    st = json.load(open('/lab/stats'))
except (OSError, ValueError):
    st = {}
if most:
    st['memory_mb'] = round(most, 1)
    room, swap = dev.get('room_mb'), dev.get('swap_mb', 0)
    if room and most > room + swap:
        problems.append('it used %d MB of memory: more than the %d MB a game finds free and the %d MB of swap' % (most, room, swap))
    elif room and most > room:
        notes.append('it used %d MB of memory, and a game finds about %d MB free: the rest goes to swap on the card, which is slow' % (most, room))
if done:
    how = 'ran to the end of the script'
elif timed_out:
    how = 'still running after %d s (stopped)' % job['time']
    problems.append('the script did not finish in %d s; --time gives it longer' % job['time'])
elif sig:
    how = 'stopped by signal %d (%s)' % (sig, signal.Signals(sig).name if sig in signal.Signals._value2member_map_ else '?')
    problems.append('it crashed: ' + how)
else:
    how = 'quit by itself, code %d' % rc
    if rc:
        problems.append('it quit with code %d' % rc)
    elif not job['may_quit']:
        problems.append('it quit before the script was through')
if not st.get('frames') and not st.get('fb0'):
    problems.append('it never showed a picture')

def work():
    """/lab/counts (src/count.c) by section of the script: millions of instructions a picture."""
    names, by = ['(start)'] + job['sections'], {}
    lines = open('/lab/counts').read().split('\n')[1:-1]  # the first picture's line is the program's start
    for l in lines:
        w = l.split()
        by.setdefault(int(w[0]), []).append([tuple(map(int, x.split(':'))) for x in w[1:]])
    out, speed = {}, {}
    at = [tuple(map(int, l.split())) for l in open('/lab/when')] if job.get('speed') and os.path.exists('/lab/when') else []
    lasted = {}  # seconds of the port's clock
    for a, b in zip(at, at[1:]):
        lasted[a[0]] = lasted.get(a[0], 0) + (b[1] - a[1]) / 1000
    for k, v in sorted(by.items()):
        each, threads = sorted(sum(x[1] for x in p) for p in v), {}
        for p in v:
            for t, n, *_ in p:
                threads[t] = threads.get(t, 0) + n
        m = lambda n: round(n / 1e6, 3)
        # the average, not the middle one: a section may be half light pictures and half heavy ones
        out[names[k]] = {'pictures': len(v), 'average': m(sum(each) / len(v)), 'heavy': m(each[min(len(v) - 1, int(len(v) * .95))]),
                         'threads': [m(n / len(v)) for n in sorted(threads.values(), reverse=True)]}
        if job.get('speed'): # a picture takes at least as long as its busiest thread, and as half of all: there are two cores
            t = sorted(max(max((x[2] for x in p if len(x) > 2), default=0), sum(x[2] for x in p if len(x) > 2) / 2) / 1e9 for p in v)
            speed[names[k]] = {'pictures': len(v), 'average_ms': round(sum(t) / len(t), 2), 'heavy_ms': round(t[min(len(t) - 1, int(len(t) * .95))], 2),
                               'worst_ms': round(t[-1], 2)}
            more = lambda i: sum(x[i] for p in v for x in p if len(x) > i) / len(v)
            speed[names[k]].update(cpu_ms=round(more(2) / 1e9, 2), l2_misses=round(more(3)), wrong_branches=round(more(4)), calls=round(more(5), 1), waiting=m(more(6)))
            if lasted.get(k, 0) >= 1:  # not more than the work allows: this computer has more cores than two
                speed[names[k]].update(seconds=round(lasted[k], 1), a_second=round(min(len(v) / lasted[k], 1000 * len(t) / max(sum(t), .001)), 1))
    return out, speed
if job['count']:
    if os.path.exists('/lab/counts'):
        st['work'], speed = work()
        if speed:
            st['speed'] = speed
    else:
        problems.append('nothing counted: the port shows its pictures in a way --count does not see')
json.dump({'device': dev['name'], 'screen': fb, 'ended': how, 'problems': problems, 'notes': notes, 'stats': st,
           'seconds': round(time.time() - t0, 1)}, open('/lab/report.json', 'w'), indent=1)
