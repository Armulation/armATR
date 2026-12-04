#!/usr/bin/env python3
"""acid800.py <test.xex>...: runs each of Altirra's Acid800 standalone tests in atrrun (an 800XL)
and prints the result it writes on the screen: its first lines of text, read from the OS's screen
memory (SAVMSC). Environment: ATRRUN, BIOS (the folder with ATARIXL.ROM and ATARIBAS.ROM), FRAMES,
DISK (the disk in drive 1, as the tests would have been loaded from; acid800.atr beside the
standalone folder when there is one)."""
import os, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

here = os.path.dirname(os.path.abspath(__file__))
atrrun = os.environ.get('ATRRUN', os.path.join(here, '..', 'build', 'atrrun'))
bios = os.environ.get('BIOS', os.path.expanduser('~/Emulation/bios'))
frames = os.environ.get('FRAMES', '900')

def text(ram):
    screen = ram[0x58] | ram[0x59] << 8
    lines = []
    for row in range(4):
        out = ''
        for b in ram[screen + row * 40: screen + row * 40 + 40]:
            c = b & 0x7F
            # ANTIC's internal codes back to ATASCII
            c = c + 0x20 if c < 0x40 else c - 0x40 if c < 0x60 else c
            out += chr(c) if 32 <= c < 127 else ' '
        lines.append(out.rstrip())
    # Lines run on: a word can break across two
    return ''.join(l.ljust(40) for l in lines).strip()

def disk(path):
    if 'DISK' in os.environ:
        return os.environ['DISK']
    atr = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(path))), 'acid800.atr')
    return atr if os.path.exists(atr) else None

def run(path):
    with tempfile.TemporaryDirectory() as tmp:
        dump = os.path.join(tmp, 'ram')
        subprocess.run([atrrun, '--system', '800', '--bios', os.path.join(bios, 'ATARIXL.ROM'), '--bios2',
                        os.path.join(bios, 'ATARIBAS.ROM'), '--dump', dump]
                       + (['--disk', disk(path)] if disk(path) else []) + [path, frames], capture_output=True, timeout=300)
        if not os.path.exists(dump):
            return path, 'NO RUN'
        return path, text(open(dump, 'rb').read())

# mod_*.xex are the suite's own modules, not tests
tests = [t for t in sys.argv[1:] if not os.path.basename(t).startswith('mod_')]
with ThreadPoolExecutor(8) as pool:
    results = list(pool.map(run, tests))
passed = 0
for path, t in results:
    squeezed = ' '.join(t.split())
    ok = 'Pass' in squeezed.replace(' ', '') and 'FAIL' not in squeezed.replace(' ', '')
    passed += ok
    skipped = 'Skipped' in squeezed
    print(f"{'pass' if ok else 'skip' if skipped else 'FAIL'}\t{os.path.basename(path)}\t{squeezed[:150]}")
print(f'{passed} of {len(results)} passed')
