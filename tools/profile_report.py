#!/usr/bin/env python3
"""The profiler's log lines (src/nx/NxProfiler.h: "prof <label>: <offset>:<count> ...") by function: the offsets
resolved with addr2line on the run's .elf, the top functions per label with their share of the samples. In the
devkitPro image (aarch64-none-elf-addr2line):
  tools/profile_report.py log.txt build/deployed/<time>.elf [top]"""
import collections
import re
import subprocess
import sys

HEAD = re.compile(r'prof (\S+): (\d+) samples, (\d+) outside')
ITEM = re.compile(r'prof (\S+):((?: [0-9a-f]+:\d+)+)')


def main(log, elf, top=30):
    totals, samples = {}, collections.defaultdict(list)
    for text in open(log, encoding='utf-8', errors='replace'):
        if m := HEAD.search(text):
            totals[m.group(1)] = (int(m.group(2)), int(m.group(3)))
            samples[m.group(1)] = []
        elif m := ITEM.search(text):
            for item in m.group(2).split():
                off, n = item.split(':')
                samples[m.group(1)].append((int(off, 16), int(n)))
    offsets = sorted({o for s in samples.values() for o, _ in s})
    out = subprocess.run(['aarch64-none-elf-addr2line', '-f', '-C', '-e', elf] + [hex(o + 32) for o in offsets],
                         capture_output=True, text=True, check=True).stdout.splitlines()
    names = {}
    for i, o in enumerate(offsets):
        func, where = out[2 * i], out[2 * i + 1].split(' ')[0]
        names[o] = f'{func[:70]}  ({where.rsplit("/", 1)[-1]})'
    for label, s in samples.items():
        n, outside = totals[label]
        byf = collections.Counter()
        for o, c in s:
            byf[names[o]] += c
        print(f'== {label}: {n} samples, {100 * outside / max(n, 1):.1f}% outside the .nro (waits)')
        for f, c in byf.most_common(top):
            print(f'{100 * c / max(n, 1):6.1f}%  {f}')


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2], int(sys.argv[3]) if len(sys.argv) > 3 else 30)
