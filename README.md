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
| Atari 2600 | 942 game files run. Against Stella at one frame of each: 429 identical, 754 within 1% (the rest are mostly games in a different state, since Stella starts with random memory). Not working: DPC+ (ARM) boards. No paddle, keypad or driving controller is chosen automatically. |
| Atari 7800 | 375 files run; 42 showed a blank or two-colour screen at the frame sampled, most of them text screens or scene changes. No BIOS, High Score Cart, XM, SOUPER, banksets or YM2151. Not compared with a reference emulator. |
| Atari 5200 | 182 files run with the BIOS; 17 showed a blank or two-colour screen at the frame sampled. Bounty Bob Strikes Back shows garbage. A scan line is drawn whole, so mid-line register changes are not shown. Not compared with a reference emulator. |
| Atari Lynx | 843 files run with the boot ROM; 25 (homebrew, mostly) were blank at the frame sampled. Sprites are drawn at once, with their time charged afterwards; no ComLynx, no display rotation. lynx-tests has not been run. |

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
