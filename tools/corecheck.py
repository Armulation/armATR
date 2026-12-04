#!/usr/bin/env python3
"""corecheck.py <frames> <atrrun script> <game>...: runs each game in the libretro core (through
retrorun, with the RetroPad presses the frontend turns into the same input) and in atrrun, and
says whether their last frames are the same. What differs is the frontend's doing: which console
it picked, its BIOS, its input. The atrrun script's console bits and port 0 bits are turned into
RetroPad bits with the table for the game's console below.

Environment: SYSTEM (the BIOS folder, default ~/Emulation/bios), CONSOLE (2600, 5200, 7800, lynx:
which atrrun --system and bit table to use; by default told by the folder name)."""
import os, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

here = os.path.dirname(os.path.abspath(__file__))
build = os.path.join(here, '..', 'build')
system = os.environ.get('SYSTEM', os.path.expanduser('~/Emulation/bios'))
frames, script, games = sys.argv[1], sys.argv[2], sys.argv[3:]
tmp = tempfile.mkdtemp()

# atrrun bits -> RetroPad bits (0 B, 2 Select, 3 Start, 4 Up, 5 Down, 6 Left, 7 Right, 8 A, 9 X)
PAD = {1: 1 << 4, 2: 1 << 5, 4: 1 << 6, 8: 1 << 7}
TABLES = {
    '2600': ({**PAD, 0x10: 1, 0x20: 1 << 8}, {1: 1 << 3, 2: 1 << 2}),
    '5200': ({**PAD, 0x10: 1, 0x20: 1 << 8, 1 << 20: 1 << 3, 1 << 21: 1 << 2}, {}),
    '7800': ({**PAD, 0x10: 1, 0x20: 1 << 8}, {1: 1 << 3, 2: 1 << 2, 4: 1 << 9}),
    'lynx': ({**PAD, 0x10: 1 << 8, 0x20: 1, 0x100: 1 << 3}, {}),
    '800': ({**PAD, 0x10: 1}, {1: 1 << 3, 2: 1 << 2, 4: 1 << 9}),
}
BIOS = {'5200': '5200.rom', '7800': '7800 BIOS (U).rom', 'lynx': 'lynxboot.img', '800': 'ATARIXL.ROM'}

def consoleOf(game):
    if os.environ.get('CONSOLE'):
        return os.environ['CONSOLE']
    folder = os.path.dirname(game).lower()
    if 'atari800' in folder or 'atarixe' in folder:
        return '800'
    return next((c for c in ('5200', '7800', 'lynx') if c in folder), '2600')

def convert(console, path):
    port, buttons = TABLES[console]
    pad = lambda bits, table: sum(v for k, v in table.items() if bits & k)
    state = {'console': 0, '0': 0}
    lines = []
    for line in open(path):
        f = line.split()
        if len(f) < 3 or line.startswith('#') or f[1] not in state:
            continue
        state[f[1]] = int(f[2], 16)
        lines.append(f"{f[0]} 0 {pad(state['0'], port) | pad(state['console'], buttons):x}\n")
    out = os.path.join(tmp, f'{console}.txt')
    open(out, 'w').writelines(lines)
    return out

def body(ppm):
    if not os.path.exists(ppm):
        return None
    data = open(ppm, 'rb').read()
    os.remove(ppm)
    return data

def run(job):
    i, game = job
    console = consoleOf(game)
    retro = convert(console, script)
    a = os.path.join(tmp, f'{i}a.ppm')
    bios = ['--bios', os.path.join(system, BIOS[console])] if console in BIOS else []
    if console == '800':
        bios += ['--bios2', os.path.join(system, 'ATARIBAS.ROM')]
    subprocess.run([os.environ.get('ATRRUN', os.path.join(build, 'atrrun')), '--system', console, *bios, '--input', script, '--ppm', a, game,
        frames], capture_output=True, timeout=600)
    prefix = os.path.join(tmp, f'{i}b')
    r = subprocess.run([os.path.join(build, 'retrorun'), os.environ.get('CORE', os.path.join(build, 'arq_atr_libretro.so')), game, frames,
        '--system', system, '--input', retro, '--ppm-range', frames, frames, prefix], capture_output=True,
        text=True, timeout=600)
    mine, theirs = body(a), body(f'{prefix}{int(frames):05d}.ppm')
    if theirs is None:
        verdict = f'NOCORE {r.stderr.strip().splitlines()[-1] if r.stderr.strip() else ""}'
    elif mine is None:
        verdict = 'NOATRRUN'
    else:
        verdict = 'same' if mine == theirs else 'DIFF'
    return f'{verdict}\t{console}\t{game}'

with ThreadPoolExecutor(os.cpu_count()) as pool:
    for line in pool.map(run, enumerate(games)):
        print(line, flush=True)
