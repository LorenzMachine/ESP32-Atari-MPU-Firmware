"""Random play on HerculesRules.cpp, no ROM needed: every ball must end, every
game must get back to attract mode, and no task may be lost.
  python stress.py [compiler ...]"""
import os, random, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__))
SW = [12, 13, 18, 19, 20, 21, 24, 25, 26, 28, 29, 32, 33, 34, 35, 36, 37, 40, 40, 40, 52, 53, 56, 57]

def game(exe, seed):
    r = random.Random(seed)
    o = ['D %d %d %d %d' % (r.randrange(256) & ~0x20, r.randrange(256), r.randrange(256) & 0xF0 | 2, r.randrange(256) & 0xF0 | 2),
         'T %d %d 0' % (r.randrange(1, 9) * 10000, r.randrange(10, 30) * 10000), 'G']
    for _ in range(r.randrange(3)): o += ['P 3 40 200', 'P 2 40 200']
    for ball in range(4 * 5 * 6):                 # players x balls, plus extra balls and repeats
        for _ in range(r.randrange(60)): o.append('P %d %d %d' % (r.choice(SW), r.randrange(5, 60), r.randrange(1, 900)))
        if r.random() < .15: o.append('P 48 40 %d' % r.randrange(1500))
        for _ in range(r.randrange(3)): o += ['S 1 1', 'R %d' % r.randrange(400), 'S 1 0', 'R 50']   # bounces
        o += ['S 1 1', 'R 90000' if r.random() < .3 else 'R 30000', 'Z']
    p = subprocess.run([exe], input='\n'.join(o) + '\n', capture_output=True, text=True, timeout=100)
    lines = p.stdout.splitlines()
    if p.returncode: return seed, 'crashed %d' % p.returncode, lines
    if 'Out of tasks' in p.stderr: return seed, 'out of tasks', lines
    if not any(l.startswith('state 0 ') for l in lines): return seed, 'game never ended', lines
    return seed, '', lines

exe = os.path.join(tempfile.mkdtemp(), 'herc.exe')
subprocess.check_call((sys.argv[1:] or ['g++']) + ['-std=c++17', '-O1', '-DGAME=2', '-fsanitize=undefined', '-I', os.path.join(HERE, 'mock'), os.path.join(HERE, 'harness.cpp'), '-o', exe])
with ThreadPoolExecutor(8) as p: res = list(p.map(lambda s: game(exe, s), range(60)))
bad = [x for x in res if x[1]]
for seed, why, lines in bad: print('seed', seed, why, lines[-3:])
print('%d of %d games fine' % (len(res) - len(bad), len(res)))
sys.exit(bool(bad))
