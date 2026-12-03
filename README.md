# armATR

An emulator for Atari's 6502 consoles, built for ARM and x86 handhelds: Atari 2600, Atari 5200,
Atari 7800 and Atari Lynx. It is written from the ground up, with the most accurate emulator of
each console as the reference its behaviour is checked against (`docs/DESIGN.md`,
`docs/REFERENCES.md`).

## Status

Every console runs games in `atrrun`, the headless runner. None is finished: the table says what
was checked and how.

| Part | State |
|---|---|
| 6502 (NMOS with undocumented opcodes, 65C02s) | Passes SingleStepTests in full, cycle by cycle |
| Atari 2600 | 941 of 942 files run (two are sound demos with a black screen, as in Stella). Against Stella at frame 400: 486 identical, 791 within 1%; the rest mostly differ in game state. Controllers are told from the game's code and Stella's per-game facts. Not working: Punch Out demake (DPC+, needs an ARM core). |
| Atari 7800 | All games run, including SOUPER (Rikki & Vikki) and the XM homebrew. Not working: Pole Position II (beta), Rampart (proto, waits on an input it never gets), the two diagnostic carts and the development card. No BIOS, High Score Cart or YM2151 yet. Not compared with a reference emulator. |
| Atari 5200 | All 181 games run with the BIOS, Bounty Bob Strikes Back included. A scan line is drawn whole, so mid-line register changes are not shown. Not compared with a reference emulator. |
| Atari Lynx | Against Gearlynx at frame 1500 of 737 cartridges: 382 identical, 468 within 1%; the rest mostly differ in game state. Sideways games are turned; the UART loops back as on a lone Lynx (no link to a second one). Not working: Grime 6502 and MultiPong 1k (BLL demos), and the cut-short .lnx of Rapid Racer (its .lyx works). |

There is no frontend yet: a libretro core and the Armulators app come next. The 5200 needs
`5200.rom` and the Lynx `lynxboot.img` (`atrrun --bios`). A bare `.bin` is taken for a 2600 game
unless `--system` says otherwise.

## Building

```sh
cmake -S . -B build
cmake --build build
```

## Licence

GPL-2.0-or-later (`LICENSE`).
