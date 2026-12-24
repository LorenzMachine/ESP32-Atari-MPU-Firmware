"""Plays scenarios.py on HerculesRules.cpp and compares scores, lamps and coils
with expected.txt, which was recorded from the original ROMs in an emulator.
  python run_test.py [compiler ...]     default compiler: g++  (or: python -m ziglang c++)"""
import json, os, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
from scenarios import R
HERE = os.path.dirname(os.path.abspath(__file__))

def script(dips, levels, steps):
    o = ['D %d %d %d %d' % dips, 'T %d %d %d' % levels, 'G']
    for s in steps:
        if s == 'x': o.append('X')
        elif s[0] == 'p': o.append('P %d 40 %d' % (s[1], s[2]))
        elif s[0] == 'drain': o += ['S 1 1', 'R %d' % s[1]]
        elif s[0] == 's': o.append('S %d %d' % s[1:])
        elif s[0] == 'r': o.append('R %d' % s[1])
    return '\n'.join(o) + '\n'

def main():
    cxx = sys.argv[1:] or ['g++']
    exe = os.path.join(tempfile.mkdtemp(), 'herc.exe')
    subprocess.check_call(cxx + ['-std=c++17', '-O1', '-Wall', '-DGAME=2', '-I', os.path.join(HERE, 'mock'),
                                 os.path.join(HERE, 'harness.cpp'), '-o', exe])
    want = json.load(open(os.path.join(HERE, 'expected.txt')))
    def play(n): return subprocess.run([exe], input=script(*R[n]), capture_output=True, text=True, timeout=60).stdout.splitlines()
    with ThreadPoolExecutor(8) as p: got = dict(zip(R, p.map(play, R)))
    bad = 0
    for n in R:
        ok = got[n] == want.get(n)
        bad += not ok
        print('ok  ' if ok else 'DIFF', n)
        if not ok:
            for k, (a, b) in enumerate(zip(got[n] + ['-'] * 9, want.get(n, []))):
                if a != b: print('     check %d  rules: %s\n              ROM:   %s' % (k + 1, a, b))
    print('%d of %d the same' % (len(R) - bad, len(R)))
    sys.exit(bad != 0)
main()
