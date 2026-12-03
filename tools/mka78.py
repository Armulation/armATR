#!/usr/bin/env python3
# mka78.py <out dir> <bin>...: writes each bare 7800 image as an .a78 with the board armATR detects,
# for emulators that need the header (A7800). An image that has one is copied as it is.
import os, re, subprocess, sys
out = sys.argv[1]
for path in sys.argv[2:]:
    data = open(path, 'rb').read()
    if data[1:10] == b'ATARI7800':
        open(os.path.join(out, os.path.basename(path)[:-4] + '.a78'), 'wb').write(data)
        continue
    r = subprocess.run([os.path.expanduser('~/armATR/build/atrrun'), '--system', '7800', path, '1'],
                       capture_output=True, text=True, env={**os.environ, 'ATR_DEBUG': '1'})
    m = re.search(r'type ([0-9a-fA-F]+) kind (\d+).*?(NTSC|PAL)', r.stderr)
    if not m:
        print('no type:', path); continue
    t, pal = int(m.group(1), 16), m.group(3) == 'PAL'
    h = bytearray(128)
    h[0] = 3
    h[1:10] = b'ATARI7800'
    name = os.path.basename(path)[:-4].encode('ascii', 'replace')[:32]
    h[17:17 + len(name)] = name
    h[49:53] = len(data).to_bytes(4, 'big')
    h[53:55] = (t & 0xFFFF).to_bytes(2, 'big')
    h[55] = h[56] = 1
    h[57] = 1 if pal else 0
    h[100:128] = b'ACTUAL CART DATA STARTS HERE'
    open(os.path.join(out, os.path.basename(path)[:-4] + '.a78'), 'wb').write(bytes(h) + data)
