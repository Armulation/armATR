#!/usr/bin/env python3
"""sheet.py <out.png> <frames> <game>...: runs each game in atrrun and tiles their last frames,
labelled, so a batch can be looked over at once. Environment: ATRRUN (the runner), ATRARGS (extra
arguments), INPUT (an input script for all)."""
import os, subprocess, sys, tempfile
from PIL import Image, ImageDraw

out, frames, games = sys.argv[1], sys.argv[2], sys.argv[3:]
runner = os.environ.get('ATRRUN', os.path.join(os.path.dirname(__file__), '..', 'build', 'atrrun'))
extra = os.environ.get('ATRARGS', '').split()
script = os.environ.get('INPUT')
tiles = []
with tempfile.TemporaryDirectory() as tmp:
    for i, game in enumerate(games):
        ppm = os.path.join(tmp, f'{i}.ppm')
        cmd = [runner, *extra, '--ppm', ppm] + (['--input', script] if script else []) + [game, frames]
        try:
            r = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
            note = (r.stderr.strip() or r.stdout.strip()).splitlines()[-1][:60] if (r.stderr or r.stdout) else ''
        except subprocess.TimeoutExpired:
            note = 'TIMEOUT'
        image = Image.open(ppm).convert('RGB') if os.path.exists(ppm) else Image.new('RGB', (160, 210), (60, 0, 0))
        image = image.resize((320, 240))
        tile = Image.new('RGB', (320, 264), (0, 0, 0))
        tile.paste(image, (0, 0))
        d = ImageDraw.Draw(tile)
        d.text((2, 241), os.path.basename(game)[:52], fill=(255, 255, 255))
        d.text((2, 252), note[:52], fill=(160, 160, 160))
        tiles.append(tile)
columns = int(os.environ.get('COLUMNS_N', 5))
rows = (len(tiles) + columns - 1) // columns
sheet = Image.new('RGB', (columns * 320, rows * 264))
for i, tile in enumerate(tiles):
    sheet.paste(tile, (i % columns * 320, i // columns * 264))
sheet.save(out)
