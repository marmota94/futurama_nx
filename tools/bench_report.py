#!/usr/bin/env python3
"""Per-level summary of a bench run's log (autotest `bench`, src/nx/NxAutotest.h): the 5 s lines of app/nx/NxMain.cpp
grouped by the level running, the first two windows after each warp left out (the load, the intro movie). "slow":
loop iterations over 20 ms (the loop's pacing jitters while the display keeps 60 fps: a queued frame covers them);
"drops": the frames the display missed, from the windows' fps (60 - fps over 5 s).
  tools/bench_report.py log.txt"""
import re
import sys

LINE = re.compile(r'frame (\d+) \[([^\]]*)\]: ([\d.]+) fps, [\d.]+ ms per frame \(game \+ render\), (\d+) draws per frame; '
                  r'cpu ([\d.]+) ms \(max ([\d.]+)\), gpu ([\d.]+) ms \(max ([\d.]+)\), longest frame ([\d.]+) ms, '
                  r'(\d+) over 20 ms; audio mix ([\d.]+) ms \(max ([\d.]+), load (\d+)%\), (\d+) underruns')
WARP = re.compile(r'trainer: Warp to (.*)')


def main(path):
    levels = []                                       # [name, [windows]]
    skip = 0
    for text in open(path, encoding='utf-8', errors='replace'):
        if m := WARP.search(text):
            levels.append([m.group(1).strip(), []])
            skip = 2
            continue
        m = LINE.search(text)
        if not m or not levels:
            continue
        if skip:
            skip -= 1
            continue
        levels[-1][1].append(m.groups())
    print(f'{"level":<14}{"fps":>6}{"cpu":>7}{"cpu max":>9}{"gpu":>7}{"gpu max":>9}{"draws":>7}{"slow":>6}'
          f'{"longest":>9}{"mix max":>9}{"drops":>7}')
    for name, w in levels:
        if not w:
            print(f'{name:<14} (no steady window)')
            continue
        n = len(w)
        avg = lambda i: sum(float(x[i]) for x in w) / n
        mx = lambda i: max(float(x[i]) for x in w)
        print(f'{name:<14}{min(float(x[2]) for x in w):6.1f}{avg(4):7.2f}{mx(5):9.2f}{avg(6):7.2f}{mx(7):9.2f}'
              f'{avg(3):7.0f}{sum(int(x[9]) for x in w):6d}{mx(8):9.1f}{mx(11):9.2f}'
              f'{sum(max(0.0, 60 - float(x[2])) * 5 for x in w):7.0f}')


if __name__ == '__main__':
    main(sys.argv[1])
