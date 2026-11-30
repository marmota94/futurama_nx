#!/usr/bin/env python3
"""Autotest commands (src/nx/NxAutotest.h) that type one of the game's cheat codes (game/app/CheatCodes.h): LT held,
each digit a press and release (Y B A X = 1 2 3 4, with RT held 5 6 7 8, White 9, Black 0), BACK at the end.
  tools/cheat_script.py <first frame> <code>   ->  press:...,press:... (comma-separated, for deploy.sh --autotest)"""
import sys

BUTTONS = {'1': 'Y', '2': 'B', '3': 'A', '4': 'X', '5': 'Y', '6': 'B', '7': 'A', '8': 'X', '9': 'WHITE', '0': 'BLACK'}
STEP, HOLD = 10, 5                                   # frames between digits, frames a button is held


def script(start, code):
    out = []
    end = start + 10 + STEP * (len(code) + 1)
    out.append(f'press:{start}:LT:{end - start + 10}')
    t = start + 10
    for c in code:
        if c in '5678':
            out.append(f'press:{t - 2}:RT:{HOLD + 4}')
        out.append(f'press:{t}:{BUTTONS[c]}:{HOLD}')
        t += STEP
    out.append(f'press:{t}:BACK:{HOLD}')
    return out


if __name__ == '__main__':
    print(','.join(script(int(sys.argv[1]), sys.argv[2])))
