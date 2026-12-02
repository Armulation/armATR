/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "cpu/m6502.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// sst nmos|cmos|rockwell|wdc <folder> [skip...]: runs Tom Harte's SingleStepTests (one JSON file per opcode,
// 10,000 instructions each) and compares the registers, the memory and every cycle's bus access.
// Opcodes named after the folder (two hex digits each) are left out.

struct Access {
	uint16_t address;
	uint8_t value;
	bool write;
};

struct Bus {
	uint8_t ram[0x10000];
	struct Access log[32];
	int count;
};

static inline uint8_t busRead(struct Bus* b, uint16_t a) {
	if (b->count < 32) {
		b->log[b->count] = (struct Access) { a, b->ram[a], false };
	}
	b->count++;
	return b->ram[a];
}

static inline void busWrite(struct Bus* b, uint16_t a, uint8_t v) {
	if (b->count < 32) {
		b->log[b->count] = (struct Access) { a, v, true };
	}
	b->count++;
	b->ram[a] = v;
}

#define M6502_BUS struct Bus
#define M6502_RD(m, a) busRead(m, a)
#define M6502_WR(m, a, v) busWrite(m, a, v)
#define M6502_NAME(x) nmos##x
#define M6502_CMOS 0
#include "cpu/m6502.inc"
#undef M6502_NAME
#undef M6502_CMOS
#define M6502_NAME(x) cmos##x
#define M6502_CMOS 1
#include "cpu/m6502.inc"
#undef M6502_NAME
#undef M6502_CMOS
#define M6502_NAME(x) rockwell##x
#define M6502_CMOS 2
#include "cpu/m6502.inc"
#undef M6502_NAME
#undef M6502_CMOS
#define M6502_NAME(x) wdc##x
#define M6502_CMOS 3
#include "cpu/m6502.inc"

static struct Bus bus;

// The next number in the text, skipping quoted strings; *quoted gets the first letter of the last
// string skipped ('r' or 'w' for a cycle's kind).
static long number(char** p, char* quoted) {
	for (;;) {
		char ch = **p;
		if (!ch) {
			return -1;
		}
		if (ch == '"') {
			if (quoted) {
				*quoted = (*p)[1];
			}
			*p = strchr(*p + 1, '"') + 1;
		} else if (ch >= '0' && ch <= '9') {
			return strtol(*p, p, 10);
		} else {
			(*p)++;
		}
	}
}

struct Regs {
	long pc, s, a, x, y, p;
	int ramCount;
	long ram[64][2];
};

// Reads "pc": .. "ram": [[a, v], ...]}
static void readRegs(char** p, struct Regs* r) {
	r->pc = number(p, NULL);
	r->s = number(p, NULL);
	r->a = number(p, NULL);
	r->x = number(p, NULL);
	r->y = number(p, NULL);
	r->p = number(p, NULL);
	r->ramCount = 0;
	char* end = strstr(*p, "]]");
	// An empty list: "ram": []
	char* open = strchr(*p, '[');
	if (open && open < end && open[1] == ']') {
		*p = open + 2;
		return;
	}
	while (*p < end) {
		r->ram[r->ramCount][0] = number(p, NULL);
		r->ram[r->ramCount][1] = number(p, NULL);
		r->ramCount++;
	}
	*p = end + 2;
}

int main(int argc, char** argv) {
	if (argc < 3) {
		fprintf(stderr, "usage: sst nmos|cmos|rockwell|wdc <folder> [skip...]\n");
		return 2;
	}
	// nmos, cmos (no bit instructions), rockwell (with them) or wdc (and WAI and STP)
	int kind = !strcmp(argv[1], "cmos") ? 1 : !strcmp(argv[1], "rockwell") ? 2 : !strcmp(argv[1], "wdc") ? 3 : 0;
	int failedOpcodes = 0;
	size_t capacity = 16 << 20;
	char* text = malloc(capacity);
	for (int opcode = 0; opcode < 256; opcode++) {
		bool skip = false;
		for (int i = 3; i < argc; i++) {
			skip |= strtol(argv[i], NULL, 16) == opcode;
		}
		if (skip) {
			continue;
		}
		char path[1024];
		snprintf(path, sizeof(path), "%s/%02x.json", argv[2], opcode);
		FILE* f = fopen(path, "rb");
		if (!f) {
			fprintf(stderr, "%s: not found\n", path);
			return 2;
		}
		size_t size = fread(text, 1, capacity - 1, f);
		fclose(f);
		text[size] = 0;
		int failures = 0, tests = 0;
		char first[512] = "";
		char* p = text;
		while ((p = strstr(p, "\"name\""))) {
			char* name = strchr(p + 6, '"') + 1;
			p = strstr(p, "\"initial\"") + 9;
			struct Regs initial, final;
			readRegs(&p, &initial);
			p = strstr(p, "\"final\"") + 7;
			readRegs(&p, &final);
			p = strstr(p, "\"cycles\"") + 8;
			struct Access expected[32];
			int cycles = 0;
			char* end = strstr(p, "]]");
			while (p < end) {
				char kind = 0;
				long a = number(&p, NULL);
				long v = number(&p, NULL);
				// The kind follows the value
				char* q = strchr(p, '"');
				kind = q[1];
				p = strchr(q + 1, '"') + 1;
				if (cycles < 32) {
					expected[cycles] = (struct Access) { a, v, kind == 'w' };
				}
				cycles++;
				while (*p == ']' && p < end) {
					p++;
				}
			}
			p = end + 2;

			struct M6502 c = { .pc = initial.pc, .s = initial.s, .a = initial.a, .x = initial.x, .y = initial.y,
				.p = initial.p };
			for (int i = 0; i < initial.ramCount; i++) {
				bus.ram[initial.ram[i][0]] = initial.ram[i][1];
			}
			bus.count = 0;
			if (kind == 1) {
				cmosStep(&bus, &c);
			} else if (kind == 2) {
				rockwellStep(&bus, &c);
			} else if (kind == 3) {
				wdcStep(&bus, &c);
			} else {
				nmosStep(&bus, &c);
			}
			bool ok = c.pc == final.pc && c.s == final.s && c.a == final.a && c.x == final.x && c.y == final.y
				&& (c.p | FLAG_U) == (final.p | FLAG_U) && bus.count == cycles;
			for (int i = 0; ok && i < final.ramCount; i++) {
				ok = bus.ram[final.ram[i][0]] == final.ram[i][1];
			}
			for (int i = 0; ok && i < cycles && i < 32; i++) {
				// A 65C02's decimal ADC or SBC with an immediate operand: the extra cycle's address
				// is the test rig's
				if (kind && (opcode == 0x69 || opcode == 0xE9) && i == 2) {
					continue;
				}
				ok = bus.log[i].address == expected[i].address && bus.log[i].value == expected[i].value
					&& bus.log[i].write == expected[i].write;
			}
			tests++;
			if (!ok && !failures++) {
				int n = snprintf(first, sizeof(first), "  %.8s: pc %04X/%04lX s %02X/%02lX a %02X/%02lX x %02X/%02lX"
					" y %02X/%02lX p %02X/%02lX (was a %02lX p %02lX)\n    got:", name, c.pc, final.pc, c.s, final.s, c.a,
					final.a, c.x, final.x, c.y, final.y, c.p, final.p, initial.a, initial.p);
				for (int i = 0; i < bus.count && i < 10; i++) {
					n += snprintf(first + n, sizeof(first) - n, " %c%04X=%02X", bus.log[i].write ? 'w' : 'r',
						bus.log[i].address, bus.log[i].value);
				}
				n += snprintf(first + n, sizeof(first) - n, "\n    want:");
				for (int i = 0; i < cycles && i < 10; i++) {
					n += snprintf(first + n, sizeof(first) - n, " %c%04X=%02X", expected[i].write ? 'w' : 'r',
						expected[i].address, expected[i].value);
				}
			}
			// Leave memory clean for the next test
			for (int i = 0; i < initial.ramCount; i++) {
				bus.ram[initial.ram[i][0]] = 0;
			}
			for (int i = 0; i < final.ramCount; i++) {
				bus.ram[final.ram[i][0]] = 0;
			}
			for (int i = 0; i < bus.count && i < 32; i++) {
				bus.ram[bus.log[i].address] = 0;
			}
		}
		if (failures) {
			failedOpcodes++;
			printf("%02X: %d of %d fail\n%s\n", opcode, failures, tests, first);
		}
	}
	printf("%s: %d opcodes fail\n", argv[1], failedOpcodes);
	return failedOpcodes != 0;
}
