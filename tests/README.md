# Tests

## The CPU

`sst nmos|cmos|rockwell|wdc <folder> [opcodes to skip]` runs Tom Harte's
[SingleStepTests](https://github.com/SingleStepTests/65x02) (MIT), one JSON file per opcode from
the set's `v1` folder:

```sh
sst nmos 6502 02 12 22 32 42 52 62 72 92 b2 d2 f2   # the 2600's, 5200's and 7800's CPU; the jam opcodes left out
sst cmos synertek65c02                               # the Lynx's
sst rockwell rockwell65c02                           # with the bit instructions (Lynx II)
sst wdc wdc65c02 cb db                               # WAI and STP have no tests
```

All four pass in full.
