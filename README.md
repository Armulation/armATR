# armATR

An emulator for Atari's 6502 consoles, built for ARM and x86 handhelds: Atari 2600, Atari 5200,
Atari 7800 and Atari Lynx. It is written from the ground up, with the most accurate emulator of
each console as the reference its behaviour is checked against (`docs/DESIGN.md`,
`docs/REFERENCES.md`).

## Status

| Part | State |
|---|---|
| 6502 (NMOS with undocumented opcodes, 65C02s) | Passes SingleStepTests in full, cycle by cycle |
| Atari 2600 | Not started |
| Atari 5200 | Not started |
| Atari 7800 | Not started |
| Atari Lynx | Not started |

There is no frontend yet: `atrrun` runs a game headless for the checks. A libretro core and the
Armulators app come after the consoles.

## Building

```sh
cmake -S . -B build
cmake --build build
```

## Licence

GPL-2.0-or-later (`LICENSE`).
