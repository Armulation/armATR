#!/usr/bin/env python3
"""lynxgames.py <Gearlynx src/game_db.h> > src/lynx/games.inc: per game facts the cartridges don't
carry (headerless images): the page size of each bank, the AUDIN line as a bank switch, the
screen's rotation and the EEPROM. By the CRC-32 of the ROM without its header."""
import re, sys

text = open(sys.argv[1]).read()
sizes = {'GLYNX_DB_SIZE_C64K': 0x100, 'GLYNX_DB_SIZE_C128K': 0x200, 'GLYNX_DB_SIZE_C256K': 0x400,
         'GLYNX_DB_SIZE_C512K': 0x800, 'GLYNX_DB_SIZE_C1024K': 0x1000, '0': 0}
flags = dict((m.group(1), int(m.group(2), 16)) for m in re.finditer(r'#define (GLYNX_DB_FLAG_\w+)\s+0x([0-9A-Fa-f]+)', text))
print('// Made by tools/lynxgames.py from the game facts in Gearlynx\'s database: CRC-32, bank 0 and')
print('// bank 1 page sizes (0 for the size\'s own), flags (1 rotate none, 2 left, 4 right, 8 180,')
print('// 16 AUDIN banking, 32-512 EEPROM 93C46-93C86, 1024 8-bit EEPROM)')
for m in re.finditer(r'\{\s*0x([0-9A-Fa-f]{8}),\s*"([^"]*)",\s*\w+,\s*(\d+),\s*([\w]+),\s*([\w]+),\s*([^}]*)\}', text):
    crc, title, size, b0, b1, f = m.groups()
    value = 0
    for name in re.findall(r'GLYNX_DB_FLAG_\w+', f):
        value |= flags[name]
    value &= 0x7FF
    print(f'{{ 0x{crc.upper()}, {sizes.get(b0, 0)}, {sizes.get(b1, 0)}, 0x{value:03X} }}, // {title}')
