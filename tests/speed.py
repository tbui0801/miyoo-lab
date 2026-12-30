#!/usr/bin/env python3
"""tests/speed.py [--fresh]: how well --speed guesses. Runs speedtest/ in the lab and puts its guesses beside the times of a real
Mini Plus (speedtest/results/mini-plus.json). The model was fitted to the small checks; the game_* ones were only guessed.
--fresh compiles src/count.c again, without building the whole image (speedtest/build.sh makes what that needs)."""
import json, os, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.realpath(__file__)))
OUT = os.path.join(ROOT, 'speedtest', 'build', 'lab')
detail = {}
SKIP = ('handoff', 'sleep_1ms', 'screen_flip')  # waiting, not work


def guesses(fresh=False):
    app = os.path.join(ROOT, 'speedtest', 'build', 'App', 'MiyooSpeedTest')
    if not os.path.exists(app + '/speedtest'):
        subprocess.run([os.path.join(ROOT, 'speedtest', 'build.sh')], check=True)
    os.makedirs(OUT, exist_ok=True)
    more = []
    if fresh:
        subprocess.run(['docker', 'run', '--rm', '-v', ROOT + '/src:/s:ro', '-v', OUT + ':/o', 'miyoo-lab-arm', 'gcc', '-O2', '-Wall', '-Werror',
                        '-shared', '-fPIC', '-I/b', '-I/s', '-o', '/o/count.so', '/s/count.c'], check=True)
        more = ['-v', OUT + '/count.so:/opt/lab/count.so:ro']
    r = subprocess.run(['docker', 'run', '--rm', '--network', 'none', '--cpus', '2', '-v', app + ':/app:ro', '-v', OUT + ':/o', *more, '--entrypoint', 'sh', 'miyoo-lab', '-c',
                        'mkdir -p /w && cp /app/speedtest /w && cd /w && truncate -s 3686400 /lab/fb0 && mkfifo /lab/event0 && echo "wait 900000" > /lab/script && '
                        'LAB_FB=640x480 LAB_COUNT=2 ' + ('LAB_SPEED_TEXT=1 ' if '--text' in sys.argv else '') + 'timeout 170 ./speedtest > /o/log.txt 2>&1; cp /lab/counts results.new results.json /o/ 2>/dev/null; true'], capture_output=True, text=True)
    text = open(OUT + '/results.json').read()
    n = json.loads(text)['checks']
    lines = [l.split()[1:] for l in open(OUT + '/counts').read().split('\n') if l]
    each = {}
    for i, (name, count) in enumerate(n.items()):
        if name in SKIP:
            continue
        t = [[int(y) for y in x.split(':')] for x in lines[i * 3 + 2] if x.count(':') > 1]
        w = max(t, key=lambda x: x[2])
        each[name] = w[2] / 1000 / count
        detail[name] = {'instructions': w[1] / count, 'l2_misses': w[3] / count, 'wrong_branches': w[4] / count}
    return each


def main():
    real = json.load(open(os.path.join(ROOT, 'speedtest', 'results', 'mini-plus.json')))['checks']
    g = guesses('--fresh' in sys.argv)
    bad = 0
    print('%-20s %12s %12s   g/r     instructions (real, guess)      L2 misses       wrong branches' % ('ns each', 'real', 'guess'))
    for name, v in g.items():
        if name not in real:
            print('%-20s %12s %12.3f' % (name, 'not yet', v))
            continue
        r = v / real[name]['ns_each']
        off = not (1 / 1.35 < r < 1.35)
        bad += off and name.startswith('game_')
        pair = lambda k: '%10.4f %9.4f' % (real[name].get(k, -1), detail[name][k])
        print('%-20s %12.3f %12.3f   %.2f %s %s %s%s' % (name, real[name]['ns_each'], v, r, pair('instructions'), pair('l2_misses'), pair('wrong_branches'), '  <--' if off else ''))
    print('the game-like checks are all within 35%' if not bad else '%d game-like checks are off by more than 35%%' % bad)
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()
