#!/usr/bin/env python3
"""pairs.py <out.png> <folder> <name>...: compare.py's kept pictures side by side, ours left."""
import os, sys
from PIL import Image, ImageDraw
out, folder, names = sys.argv[1], sys.argv[2], sys.argv[3:]
tiles = []
for n in names:
    key = n.replace(' ', '_')
    tile = Image.new('RGB', (644, 262), (40, 40, 40))
    for i, side in enumerate(('ours', 'theirs')):
        p = os.path.join(folder, f'{key}.{side}.ppm')
        if os.path.exists(p):
            tile.paste(Image.open(p).convert('RGB').resize((320, 250)), (i * 324, 0))
    ImageDraw.Draw(tile).text((2, 251), n[:100], fill=(255, 255, 255))
    tiles.append(tile)
cols = 2
sheet = Image.new('RGB', (cols * 648, ((len(tiles) + cols - 1) // cols) * 264))
for i, t in enumerate(tiles):
    sheet.paste(t, (i % cols * 648, i // cols * 264))
sheet.save(out)
