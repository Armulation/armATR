#!/usr/bin/env python3
"""survey.py <frames> <game>...: one line per game: how the run ended, the board, lines per frame,
and how many colours the last frame has (1 means a blank screen). Environment as sheet.py."""
import os, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

frames, games = sys.argv[1], sys.argv[2:]
runner = os.environ.get('ATRRUN', os.path.join(os.path.dirname(__file__), '..', 'build', 'atrrun'))
extra = os.environ.get('ATRARGS', '').split()
script = os.environ.get('INPUT')
tmp = tempfile.mkdtemp()

def run(job):
    i, game = job
    ppm = os.path.join(tmp, f'{i}.ppm')
    cmd = [runner, *extra, '--ppm', ppm] + (['--input', script] if script else []) + [game, frames]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=300, env={**os.environ, 'ATR_DEBUG': '1'})
        status = 'ok' if r.returncode == 0 else f'rc{r.returncode}'
        info = r.stderr.strip().splitlines()[-1] if r.stderr.strip() else ''
    except subprocess.TimeoutExpired:
        status, info = 'TIMEOUT', ''
    colours = 0
    if os.path.exists(ppm):
        data = open(ppm, 'rb').read()
        body = data[data.index(b'255\n') + 4:]
        colours = len({body[k:k + 3] for k in range(0, len(body), 3)})
        os.remove(ppm)
    return f'{status}\t{colours}\t{info}\t{game}'

with ThreadPoolExecutor(8) as pool:
    for line in pool.map(run, enumerate(games)):
        print(line, flush=True)
