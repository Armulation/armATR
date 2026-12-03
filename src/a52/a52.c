/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "atr.h"
#include "common/blip.h"
#include "common/pokey.h"
#include "cpu/m6502.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The Atari 5200: Sally, ANTIC, GTIA and POKEY, 16K of RAM, a 2K BIOS and up to 32K of cartridge.
// ANTIC walks a display list a scan line at a time, stealing the CPU's cycles for what it fetches;
// GTIA adds the players and missiles, sorts out priority and records collisions. A scan line is
// 114 machine cycles, and is drawn whole at the cycle WSYNC releases the CPU, so a display list
// interrupt's writes land on the line they would.

// AtrPort.buttons: the stick as a D-pad (or x and y for the real thing), the two fire buttons, the
// keypad's twelve keys from A52_KEY (1 2 3 4 5 6 7 8 9 * 0 #), then Start, Pause and Reset
enum {
	A52_UP = 1, A52_DOWN = 2, A52_LEFT = 4, A52_RIGHT = 8, A52_FIRE = 16, A52_FIRE_TOP = 32, A52_KEY = 1 << 8,
	A52_START = 1 << 20, A52_PAUSE = 1 << 21, A52_RESET = 1 << 22
};

enum { LINE_CYCLES = 114, LINES = 262, FIRST_LINE = 8, HEIGHT = 240, WIDTH = 384, LEFT_CLOCK = 32 };

struct Antic {
	uint8_t dmactl, chactl, chbase, pmbase, hscrol, vscrol, nmien, nmist;
	uint16_t dlist, scan;
	// The row being shown: its instruction, the scan line within it and its last, and its bytes
	uint8_t instruction, rowLine, rowLast;
	bool rowDli, vscrolling, waitVblank;
	uint8_t row[48];
	uint8_t rowBytes;
	int line;
};

struct Gtia {
	uint8_t hposp[4], hposm[4], sizep[4], sizem, grafp[4], grafm, color[9], prior, vdelay, gractl, consol;
	// Collisions: missiles and players against the playfields and against players
	uint8_t mpf[4], ppf[4], mpl[4], ppl[4];
};

struct A52 {
	struct M6502 cpu;
	struct Antic antic;
	struct Gtia gtia;
	struct Pokey pokey;
	uint8_t ram[0x4000];
	uint8_t bios[0x800];
	// What shows at each 4K from $4000 to $BFFF, as an offset into the cartridge
	uint32_t map[8];
	uint8_t bus;
	// The line: its cycle, and how many of the cycles left are ANTIC's
	int cycle, stolen;
	bool wsync, drawn, frameDone;
	struct AtrInput input;
	uint32_t colors[256];
	uint32_t pixels[WIDTH * HEIGHT];
	struct Blip blip;
	int soundLevel;
	uint8_t* rom;
	uint32_t romSize;
	bool bountyBob;
	uint32_t bobBase;
};

// --- GTIA

enum { COLPM0, COLPM1, COLPM2, COLPM3, COLPF0, COLPF1, COLPF2, COLPF3, COLBK };

// A scan line's playfield, as ANTIC makes it: for each colour clock the colour register it shows
// (COLBK for none) and, for the one-bit high resolution modes, the two half-clock pixels
struct Playfield {
	uint8_t reg[228];
	uint8_t hires[228];
	bool hiresLine;
	// The GTIA modes: a four-bit value every two colour clocks
	uint8_t value[228];
};

static void drawLine(struct A52* a, const struct Playfield* pf) {
	struct Gtia* g = &a->gtia;
	int y = a->antic.line - FIRST_LINE;
	// Where the players and missiles are, by colour clock
	uint8_t players[228], missiles[228];
	memset(players, 0, sizeof(players));
	memset(missiles, 0, sizeof(missiles));
	for (int i = 0; i < 4; i++) {
		static const uint8_t widths[4] = { 1, 2, 1, 4 };
		int width = widths[g->sizep[i] & 3];
		for (int bit = 0; bit < 8; bit++) {
			if (!(g->grafp[i] >> (7 - bit) & 1)) {
				continue;
			}
			for (int w = 0; w < width; w++) {
				int x = g->hposp[i] + bit * width + w;
				if (x < 228) {
					players[x] |= 1 << i;
				}
			}
		}
		width = widths[g->sizem >> (i * 2) & 3];
		for (int bit = 0; bit < 2; bit++) {
			if (!(g->grafm >> (i * 2 + 1 - bit) & 1)) {
				continue;
			}
			for (int w = 0; w < width; w++) {
				int x = g->hposm[i] + bit * width + w;
				if (x < 228) {
					missiles[x] |= 1 << i;
				}
			}
		}
	}
	uint32_t* out = y >= 0 && y < HEIGHT ? a->pixels + (size_t) y * WIDTH : NULL;
	bool fifth = g->prior & 0x10;
	int mode = g->prior >> 6;
	for (int x = LEFT_CLOCK; x < LEFT_CLOCK + WIDTH / 2; x++) {
		uint8_t reg = pf->reg[x];
		uint8_t p = players[x], m = missiles[x];
		// The playfield as collisions see it: one bit for each of PF0-PF3
		uint8_t field = reg >= COLPF0 && reg <= COLPF3 ? 1 << (reg - COLPF0) : 0;
		if (pf->hiresLine) {
			field = pf->hires[x] ? 4 : 0;
		}
		for (int i = 0; i < 4; i++) {
			if (m >> i & 1) {
				g->mpf[i] |= field;
				g->mpl[i] |= p;
			}
			if (p >> i & 1) {
				g->ppf[i] |= field;
				g->ppl[i] |= p & ~(1 << i);
			}
		}
		if (!out) {
			continue;
		}
		// Missiles take their players' colours, or with the fifth player enabled PF3's
		uint8_t objects = p;
		bool five = false;
		if (fifth) {
			five = m;
		} else {
			objects |= m;
		}
		uint8_t color;
		uint8_t fieldReg = reg;
		if (five) {
			fieldReg = COLPF3;
		}
		// Priority: which of players 0-1, players 2-3, playfields 0-1 and playfields 2-3 is in front
		bool p01 = objects & 3, p23 = objects & 12;
		bool pf01 = fieldReg == COLPF0 || fieldReg == COLPF1, pf23 = fieldReg == COLPF2 || fieldReg == COLPF3;
		if (pf->hiresLine) {
			pf01 = false;
			pf23 = fieldReg == COLPF2 || fieldReg == COLPF3;
		}
		uint8_t order = g->prior & 15;
		bool showP01, showP23;
		if (order & 8) {
			showP01 = p01 && !pf01;
			showP23 = p23 && !pf01 && !p01;
		} else if (order & 4) {
			showP01 = p01 && !pf01 && !pf23;
			showP23 = p23 && !pf01 && !pf23 && !p01;
		} else if (order & 2) {
			showP01 = p01;
			showP23 = p23 && !p01 && !pf01 && !pf23;
		} else {
			showP01 = p01;
			showP23 = p23 && !p01;
		}
		if (showP01) {
			color = g->color[objects & 1 ? COLPM0 : COLPM1];
			if ((g->prior & 0x20) && (objects & 3) == 3) {
				color = g->color[COLPM0] | g->color[COLPM1];
			}
		} else if (showP23) {
			color = g->color[objects & 4 ? COLPM2 : COLPM3];
			if ((g->prior & 0x20) && (objects & 12) == 12) {
				color = g->color[COLPM2] | g->color[COLPM3];
			}
		} else {
			color = g->color[fieldReg];
		}
		bool object = showP01 || showP23;
		uint32_t left, right;
		if (mode && !object && !five) {
			// The GTIA modes: sixteen brightnesses of the background's hue, nine registers, or
			// sixteen hues at the background's brightness
			uint8_t v = pf->value[x];
			if (mode == 1) {
				color = (g->color[COLBK] & 0xF0) | v;
			} else if (mode == 3) {
				color = v ? (v << 4 | (g->color[COLBK] & 0x0F)) : g->color[COLBK] & 0xF0;
			} else {
				static const uint8_t regs[16] = { COLPM0, COLPM1, COLPM2, COLPM3, COLPF0, COLPF1, COLPF2, COLPF3, COLBK,
					COLBK, COLBK, COLBK, COLPF0, COLPF1, COLPF2, COLPF3 };
				color = g->color[regs[v]];
			}
			left = right = a->colors[color];
		} else if (pf->hiresLine && !mode) {
			// A lit high resolution pixel is whatever is under it at PF1's brightness
			uint8_t lit = (color & 0xF0) | (g->color[COLPF1] & 0x0F);
			left = a->colors[pf->hires[x] & 2 ? lit : color];
			right = a->colors[pf->hires[x] & 1 ? lit : color];
		} else {
			left = right = a->colors[color];
		}
		out[(x - LEFT_CLOCK) * 2] = left;
		out[(x - LEFT_CLOCK) * 2 + 1] = right;
	}
}

// --- ANTIC

static inline uint8_t anticRead(struct A52* a, uint16_t address);

static const uint8_t modeHeight[16] = { 1, 1, 8, 10, 8, 16, 8, 16, 8, 4, 4, 2, 1, 2, 1, 1 };
// Bytes a row takes at the normal width
static const uint8_t modeBytes[16] = { 0, 0, 40, 40, 40, 40, 20, 20, 10, 10, 20, 20, 20, 40, 40, 40 };

// Starts the next row of the display list; gives the cycles its fetches take
static int nextRow(struct A52* a) {
	struct Antic* n = &a->antic;
	int cost = 0;
	if (n->waitVblank || !(n->dmactl & 0x20)) {
		n->instruction = 0;
		n->rowLine = n->rowLast = 0;
		n->rowDli = false;
		n->rowBytes = 0;
		return 0;
	}
	uint8_t ir = anticRead(a, n->dlist);
	n->dlist = (n->dlist & 0xFC00) | ((n->dlist + 1) & 0x3FF);
	cost++;
	uint8_t mode = ir & 15;
	n->instruction = ir;
	n->rowDli = ir & 0x80;
	n->rowLine = 0;
	n->rowBytes = 0;
	bool scrolls = false;
	if (mode == 0) {
		n->rowLast = ir >> 4 & 7;
	} else if (mode == 1) {
		uint16_t low = anticRead(a, n->dlist);
		uint16_t to = low | anticRead(a, (n->dlist & 0xFC00) | ((n->dlist + 1) & 0x3FF)) << 8;
		n->dlist = to;
		cost += 2;
		n->rowLast = 0;
		if (ir & 0x40) {
			// Jump and wait for the vertical blank: blank lines until then
			n->waitVblank = true;
		}
	} else {
		if (ir & 0x40) {
			uint16_t low = anticRead(a, n->dlist);
			n->scan = low | anticRead(a, (n->dlist & 0xFC00) | ((n->dlist + 1) & 0x3FF)) << 8;
			n->dlist = (n->dlist & 0xFC00) | ((n->dlist + 2) & 0x3FF);
			cost += 2;
		}
		n->rowLast = modeHeight[mode] - 1;
		scrolls = ir & 0x20;
	}
	// Vertical scrolling: the first scrolled row starts VSCROL lines in, and the row after the
	// last one ends there
	if (scrolls && !n->vscrolling) {
		n->rowLine = n->vscrol & 15;
		if (n->rowLine > n->rowLast) {
			n->rowLine = n->rowLast;
		}
	} else if (!scrolls && n->vscrolling && mode >= 2) {
		n->rowLast = n->vscrol & 15;
	} else if (!scrolls && n->vscrolling && mode == 0) {
		n->rowLast = n->vscrol & 15;
	}
	n->vscrolling = scrolls;
	if (mode >= 2) {
		// The row's bytes are fetched on its first line, at the width DMACTL sets (or the next
		// wider when the row scrolls sideways)
		int width = n->dmactl & 3;
		if (width && (ir & 0x10) && width < 3) {
			width++;
		}
		static const uint8_t scale[4] = { 0, 4, 5, 6 };
		n->rowBytes = modeBytes[mode] * scale[width] / 5;
		for (int i = 0; i < n->rowBytes; i++) {
			n->row[i] = anticRead(a, (n->scan & 0xF000) | ((n->scan + i) & 0xFFF));
		}
		n->scan = (n->scan & 0xF000) | ((n->scan + n->rowBytes) & 0xFFF);
		cost += n->rowBytes;
	}
	return cost;
}

// Makes the playfield of the current scan line from the row's bytes
static void playfield(struct A52* a, struct Playfield* pf) {
	struct Antic* n = &a->antic;
	memset(pf->reg, COLBK, sizeof(pf->reg));
	memset(pf->hires, 0, sizeof(pf->hires));
	memset(pf->value, 0, sizeof(pf->value));
	uint8_t mode = n->instruction & 15;
	pf->hiresLine = mode == 2 || mode == 3 || mode == 15;
	int width = n->dmactl & 3;
	if (mode < 2 || !width || !n->rowBytes) {
		pf->hiresLine = false;
		return;
	}
	// Colour clocks the playfield covers, and where the fetched data starts
	static const uint8_t starts[4] = { 0, 64, 48, 32 };
	static const uint8_t ends[4] = { 0, 192, 208, 224 };
	int from = starts[width], to = ends[width], data = from;
	if (n->instruction & 0x10) {
		int fetched = width < 3 ? width + 1 : 3;
		data = starts[fetched] + (n->hscrol & 15);
	}
	int line = n->rowLine;
	// Colour clocks per byte
	int perByte = mode == 2 || mode == 3 || mode == 4 || mode == 5 || mode == 13 || mode == 14 || mode == 15 ? 4
		: mode == 8 ? 16 : 8;
	for (int i = 0; i < n->rowBytes; i++) {
		uint8_t byte = n->row[i];
		int x = data + i * perByte;
		// Each mode gives a colour register per colour clock, in pixels of 1, 2 or 4 clocks
		uint8_t regs[16];
		uint8_t fine[16];
		memset(fine, 0, sizeof(fine));
		switch (mode) {
		case 2:
		case 3: {
			// 40 column text: eight pixels of one bit, inverse or blank with the top bit
			uint8_t glyph = 0;
			int row = line;
			bool show = true;
			if (mode == 3) {
				// Ten lines: the lower case quarter of the set has its descenders below
				if ((byte & 0x60) == 0x60) {
					show = line >= 2;
					row = line >= 8 ? line - 8 : line;
				} else {
					show = line < 8;
				}
			}
			if (n->chactl & 4) {
				row = 7 - (row & 7);
			}
			if (show) {
				glyph = anticRead(a, ((n->chbase & 0xFC) << 8) + (byte & 0x7F) * 8 + (row & 7));
			}
			if (byte & 0x80) {
				if (n->chactl & 1) {
					glyph = 0;
				}
				if (n->chactl & 2) {
					glyph ^= 0xFF;
				}
			}
			for (int k = 0; k < 4; k++) {
				regs[k] = COLPF2;
				fine[k] = glyph >> (6 - k * 2) & 3;
			}
			break;
		}
		case 4:
		case 5: {
			// 40 column text in four colours; the top bit swaps PF2 for PF3
			int row = mode == 5 ? line >> 1 : line;
			if (n->chactl & 4) {
				row = 7 - row;
			}
			uint8_t glyph = anticRead(a, ((n->chbase & 0xFC) << 8) + (byte & 0x7F) * 8 + (row & 7));
			for (int k = 0; k < 4; k++) {
				uint8_t v = glyph >> (6 - k * 2) & 3;
				regs[k] = v == 0 ? COLBK : v == 1 ? COLPF0 : v == 2 ? COLPF1 : byte & 0x80 ? COLPF3 : COLPF2;
			}
			break;
		}
		case 6:
		case 7: {
			// 20 column text: the top two bits pick the colour
			int row = mode == 7 ? line >> 1 : line;
			if (n->chactl & 4) {
				row = 7 - row;
			}
			uint8_t glyph = anticRead(a, ((n->chbase & 0xFE) << 8) + (byte & 0x3F) * 8 + (row & 7));
			for (int k = 0; k < 8; k++) {
				regs[k] = glyph >> (7 - k) & 1 ? COLPF0 + (byte >> 6) : COLBK;
			}
			break;
		}
		case 8:
		case 10:
		case 13:
		case 14: {
			// Four colours: four pixels of two bits
			int clocks = perByte / 4;
			for (int k = 0; k < perByte; k++) {
				uint8_t v = byte >> (6 - (k / clocks) * 2) & 3;
				regs[k] = v ? COLPF0 + v - 1 : COLBK;
			}
			break;
		}
		case 9:
		case 11:
		case 12: {
			// Two colours: eight pixels of one bit
			int clocks = perByte / 8;
			for (int k = 0; k < perByte; k++) {
				regs[k] = byte >> (7 - k / clocks) & 1 ? COLPF0 : COLBK;
			}
			break;
		}
		default:
			// Mode F: eight high resolution pixels
			for (int k = 0; k < 4; k++) {
				regs[k] = COLPF2;
				fine[k] = byte >> (6 - k * 2) & 3;
			}
			break;
		}
		for (int k = 0; k < perByte; k++) {
			int at = x + k;
			if (at >= from && at < to && at < 228) {
				pf->reg[at] = regs[k];
				pf->hires[at] = fine[k];
				if (pf->hiresLine) {
					// The GTIA modes read the same bits four at a time
					pf->value[at] = k < 2 ? byte >> 4 : byte & 15;
				}
			}
		}
	}
}

// Player and missile DMA: a byte for each from PMBASE's page, every line or every other
static int spriteDma(struct A52* a) {
	struct Antic* n = &a->antic;
	struct Gtia* g = &a->gtia;
	int cost = 0;
	bool single = n->dmactl & 0x10;
	int line = n->line;
	uint16_t base = (n->pmbase & (single ? 0xF8 : 0xFC)) << 8;
	if ((n->dmactl & 0x0C) && (g->gractl & 1)) {
		bool hold = !single && (g->vdelay & 0x0F) && (line & 1);
		(void) hold;
		g->grafm = anticRead(a, single ? base + 0x300 + line : base + 0x180 + (line >> 1));
		cost++;
	}
	if ((n->dmactl & 0x08) && (g->gractl & 2)) {
		for (int i = 0; i < 4; i++) {
			// VDELAY holds a player's byte a line, for half-line positioning at double height
			if (!single && (g->vdelay >> (4 + i) & 1) && !(line & 1)) {
				continue;
			}
			g->grafp[i] = anticRead(a, single ? base + 0x400 + i * 0x100 + line : base + 0x200 + i * 0x80 + (line >> 1));
		}
		cost += 4;
	}
	return cost;
}

static void sound(struct A52* a) {
	int level = a->pokey.level * 500;
	if (level != a->soundLevel) {
		uint32_t at = (uint32_t) (a->antic.line * LINE_CYCLES + a->cycle);
		blipDelta(&a->blip, 0, at, level - a->soundLevel);
		blipDelta(&a->blip, 1, at, level - a->soundLevel);
		a->soundLevel = level;
	}
}

static void lineStart(struct A52* a) {
	struct Antic* n = &a->antic;
	a->stolen = 9;
	a->drawn = false;
	if (n->line == 248) {
		// The vertical blank: the display list waits for the next frame
		n->nmist = (n->nmist & 0x20) | 0x40;
		if (n->nmien & 0x40) {
			a->cpu.nmi = true;
		}
	}
	if (n->line < FIRST_LINE || n->line >= 248) {
		n->instruction = 0;
		n->rowBytes = 0;
		if (n->line == FIRST_LINE - 1) {
			n->waitVblank = false;
			n->vscrolling = false;
			n->rowLine = n->rowLast = 0;
		}
		return;
	}
	if (n->line == FIRST_LINE || n->rowLine >= n->rowLast) {
		a->stolen += nextRow(a);
	} else {
		n->rowLine++;
		// Character modes fetch their glyphs' rows again on every line
		uint8_t mode = n->instruction & 15;
		if (mode >= 2 && mode <= 7) {
			a->stolen += n->rowBytes;
		}
	}
	uint8_t mode = n->instruction & 15;
	if (mode >= 2 && mode <= 7 && n->rowLine == (n->vscrolling ? n->rowLine : 0)) {
		a->stolen += 0;
	}
	a->stolen += spriteDma(a);
	if (a->stolen > 105) {
		a->stolen = 105;
	}
	// A display list interrupt comes on the last line of its row
	if (n->rowDli && n->rowLine == n->rowLast && !n->waitVblank) {
		n->nmist = (n->nmist & 0x20) | 0x80;
		if (n->nmien & 0x80) {
			a->cpu.nmi = true;
		}
	}
}

static void lineDraw(struct A52* a) {
	if (a->drawn) {
		return;
	}
	a->drawn = true;
	struct Playfield pf;
	if (a->antic.line >= FIRST_LINE && a->antic.line < 248) {
		playfield(a, &pf);
		drawLine(a, &pf);
	}
}

// One CPU cycle. ANTIC's stolen cycles are taken as a block at the start of the line.
static inline void cycle(struct A52* a) {
	if (a->wsync) {
		// WSYNC stops the CPU until cycle 104 of the line
		a->wsync = false;
		while (a->cycle != 104) {
			a->cycle++;
			pokeyClock(&a->pokey);
			if (a->cycle >= LINE_CYCLES) {
				lineDraw(a);
				a->cycle = 0;
				if (++a->antic.line >= LINES) {
					a->antic.line = 0;
					a->frameDone = true;
				}
				lineStart(a);
			}
		}
		sound(a);
	}
	if (a->cycle == 0 && a->stolen) {
		for (int i = 0; i < a->stolen; i++) {
			pokeyClock(&a->pokey);
		}
		a->cycle = a->stolen;
		a->stolen = 0;
		sound(a);
	}
	if (a->cycle >= 104 && !a->drawn) {
		lineDraw(a);
	}
	a->cycle++;
	int before = a->pokey.level;
	pokeyClock(&a->pokey);
	if (a->pokey.level != before) {
		sound(a);
	}
	a->cpu.irq = pokeyIrq(&a->pokey);
	if (a->cycle >= LINE_CYCLES) {
		lineDraw(a);
		a->cycle = 0;
		if (++a->antic.line >= LINES) {
			a->antic.line = 0;
			a->frameDone = true;
		}
		lineStart(a);
	}
}

// --- The bus

static uint8_t keyCode(const struct A52* a, bool* down) {
	// The keypad of the controller CONSOL selects
	static const uint8_t codes[15] = { 0x3F, 0x3D, 0x3B, 0x37, 0x35, 0x33, 0x2F, 0x2D, 0x2B, 0x27, 0x25, 0x23, 0x39,
		0x31, 0x29 };
	uint32_t keys = a->input.port[a->gtia.consol & 3].buttons / A52_KEY;
	for (int i = 0; i < 15; i++) {
		if (keys >> i & 1) {
			*down = true;
			return codes[i];
		}
	}
	*down = false;
	return 0xFF;
}

static uint8_t gtiaRead(struct A52* a, uint16_t address) {
	struct Gtia* g = &a->gtia;
	uint8_t reg = address & 0x1F;
	if (reg < 4) {
		return g->mpf[reg] & 15;
	}
	if (reg < 8) {
		return g->ppf[reg - 4] & 15;
	}
	if (reg < 12) {
		return g->mpl[reg - 8] & 15;
	}
	if (reg < 16) {
		return g->ppl[reg - 12] & 15;
	}
	if (reg < 20) {
		return a->input.port[reg - 16].buttons & A52_FIRE ? 0 : 1;
	}
	if (reg == 0x14) {
		// NTSC
		return 0x0F;
	}
	if (reg == 0x1F) {
		return g->consol & 15;
	}
	return 0x0F;
}

static void gtiaWrite(struct A52* a, uint16_t address, uint8_t value) {
	struct Gtia* g = &a->gtia;
	uint8_t reg = address & 0x1F;
	if (reg < 4) {
		g->hposp[reg] = value;
	} else if (reg < 8) {
		g->hposm[reg - 4] = value;
	} else if (reg < 12) {
		g->sizep[reg - 8] = value;
	} else if (reg == 12) {
		g->sizem = value;
	} else if (reg < 17) {
		g->grafp[reg - 13] = value;
	} else if (reg == 17) {
		g->grafm = value;
	} else if (reg < 27) {
		g->color[reg - 18] = value & 0xFE;
	} else if (reg == 27) {
		g->prior = value;
	} else if (reg == 28) {
		g->vdelay = value;
	} else if (reg == 29) {
		g->gractl = value;
	} else if (reg == 30) {
		memset(g->mpf, 0, 16);
	} else {
		g->consol = value;
	}
}

static inline uint8_t peek(struct A52* a, uint16_t address) {
	if (address < 0x4000) {
		return a->ram[address];
	}
	if (address < 0xC000) {
		uint32_t at = a->map[(address - 0x4000) >> 12];
		return at == 0xFFFFFFFFu ? 0xFF : a->rom[at + (address & 0xFFF)];
	}
	if (address >= 0xF800) {
		return a->bios[address & 0x7FF];
	}
	return 0xFF;
}

static inline uint8_t anticRead(struct A52* a, uint16_t address) {
	return peek(a, address);
}

static void bountyBob(struct A52* a, uint16_t address) {
	// Two banked 4K windows, each with its four hotspots
	if ((address & 0xE000) == 0x4000 && (address & 0xFFF) >= 0xFF6 && (address & 0xFFF) <= 0xFF9) {
		int window = address >> 12 & 1;
		a->map[window] = a->bobBase + (window ? 0x4000 : 0) + ((address & 0xFFF) - 0xFF6) * 0x1000;
	}
}

static inline uint8_t busRead(struct A52* a, uint16_t address) {
	cycle(a);
	uint8_t value;
	if (address < 0xC000 || address >= 0xF800) {
		if (a->bountyBob) {
			bountyBob(a, address);
		}
		value = peek(a, address);
	} else if (address < 0xD000) {
		value = gtiaRead(a, address);
	} else if (address >= 0xD400 && address < 0xD500) {
		struct Antic* n = &a->antic;
		switch (address & 15) {
		case 11:
			value = n->line >> 1;
			break;
		case 15:
			value = n->nmist | 0x1F;
			break;
		default:
			value = 0xFF;
			break;
		}
	} else if (address >= 0xE800 && address < 0xF000) {
		if ((address & 15) == 9) {
			bool down;
			value = keyCode(a, &down);
		} else {
			value = pokeyRead(&a->pokey, address);
		}
	} else {
		value = 0xFF;
	}
	a->bus = value;
	return value;
}

static inline void busWrite(struct A52* a, uint16_t address, uint8_t value) {
	cycle(a);
	a->bus = value;
	if (address < 0x4000) {
		a->ram[address] = value;
	} else if (address < 0xC000) {
		if (a->bountyBob) {
			bountyBob(a, address);
		}
	} else if (address < 0xD000) {
		gtiaWrite(a, address, value);
	} else if (address >= 0xD400 && address < 0xD500) {
		struct Antic* n = &a->antic;
		switch (address & 15) {
		case 0:
			n->dmactl = value;
			break;
		case 1:
			n->chactl = value;
			break;
		case 2:
			n->dlist = (n->dlist & 0xFF00) | value;
			break;
		case 3:
			n->dlist = (n->dlist & 0x00FF) | value << 8;
			break;
		case 4:
			n->hscrol = value;
			break;
		case 5:
			n->vscrol = value;
			break;
		case 7:
			n->pmbase = value;
			break;
		case 9:
			n->chbase = value;
			break;
		case 10:
			a->wsync = true;
			break;
		case 14:
			n->nmien = value;
			break;
		case 15:
			n->nmist = 0x1F;
			break;
		}
	} else if (address >= 0xE800 && address < 0xF000) {
		pokeyWrite(&a->pokey, address, value);
		sound(a);
	}
}

#define M6502_BUS struct A52
#define M6502_RD(m, a) busRead(m, a)
#define M6502_WR(m, a, v) busWrite(m, a, v)
#define M6502_NAME(x) a52Cpu##x
#define M6502_CMOS 0
#include "cpu/m6502.inc"

// GTIA's colours: 16 hues around the subcarrier's phase at 16 brightnesses
static void makeColors(struct A52* a) {
	const double pi = 3.14159265358979323846;
	for (int i = 0; i < 256; i++) {
		int hue = i >> 4, luma = i & 15;
		double y = luma / 15.0, r = y, g = y, b = y;
		if (hue) {
			double angle = (-44 + (hue - 1) * 25.7) * pi / 180;
			double in = 0.26 * cos(angle), q = 0.26 * sin(angle);
			y = 0.06 + y * 0.88;
			r = y + 0.956 * in + 0.621 * q;
			g = y - 0.272 * in - 0.647 * q;
			b = y - 1.106 * in + 1.703 * q;
		}
		double rgb[3] = { r, g, b };
		uint32_t pixel = 0;
		for (int c = 0; c < 3; c++) {
			double v = rgb[c] < 0 ? 0 : rgb[c] > 1 ? 1 : rgb[c];
			pixel = pixel << 8 | (uint32_t) (v * 255 + 0.5);
		}
		a->colors[i] = pixel;
	}
}

static void updateInput(struct A52* a) {
	// Each stick's two pots: the count the scan stops at, about 6 at one end and 220 at the other
	for (int i = 0; i < 4; i++) {
		const struct AtrPort* p = &a->input.port[i];
		int x = 114 + p->x * 106 / 32768, y = 114 + p->y * 106 / 32768;
		if (p->buttons & A52_LEFT) {
			x = 6;
		} else if (p->buttons & A52_RIGHT) {
			x = 220;
		}
		if (p->buttons & A52_UP) {
			y = 6;
		} else if (p->buttons & A52_DOWN) {
			y = 220;
		}
		a->pokey.pot[i * 2] = x;
		a->pokey.pot[i * 2 + 1] = y;
	}
	bool down;
	uint8_t code = keyCode(a, &down);
	pokeyKey(&a->pokey, down, code);
	// The top fire button is the keyboard's shift line, and pressing it the break key's interrupt
	bool top = a->input.port[a->gtia.consol & 3].buttons & A52_FIRE_TOP;
	if (top && !a->pokey.shiftDown) {
		pokeyBreak(&a->pokey);
	}
	a->pokey.shiftDown = top;
}

static void power(struct A52* a) {
	memset(&a->cpu, 0, sizeof(a->cpu));
	memset(a->ram, 0, sizeof(a->ram));
	memset(&a->antic, 0, sizeof(a->antic));
	memset(&a->gtia, 0, sizeof(a->gtia));
	pokeyReset(&a->pokey);
	a->antic.nmist = 0x1F;
	a->cycle = 0;
	a->stolen = 0;
	a->wsync = false;
	a->cpu.s = 0xFD;
	a->cpu.p = FLAG_I | FLAG_U;
	a52CpuReset(a, &a->cpu);
}

// How well a 16K image fits being two 8K chips (each showing twice) or one 16K chip: the number
// of its subroutine calls that land just after a return or a jump, where subroutines start
static int fit(const uint8_t* rom, bool two) {
	int found = 0;
	for (size_t i = 0; i + 2 < 0x4000; i++) {
		if (rom[i] != 0x20) {
			continue;
		}
		uint16_t target = rom[i + 1] | rom[i + 2] << 8;
		if (target < 0x4000 || target >= 0xC000) {
			continue;
		}
		uint32_t at = two ? (target < 0x8000 ? 0 : 0x2000) + (target & 0x1FFF) : target & 0x3FFF;
		if (at >= 3 && (rom[at - 1] == 0x60 || rom[at - 3] == 0x4C)) {
			found++;
		}
	}
	return found;
}

static void* create(const struct AtrGame* game, char* error, size_t errorSize) {
	if (!game->bios || game->biosSize < 0x800) {
		snprintf(error, errorSize, "the Atari 5200 needs its BIOS (5200.rom, 2048 bytes)");
		return NULL;
	}
	struct A52* a = calloc(1, sizeof(*a));
	if (!a) {
		return NULL;
	}
	memcpy(a->bios, game->bios + game->biosSize - 0x800, 0x800);
	size_t size = game->size;
	a->rom = malloc(size < 0x1000 ? 0x1000 : size);
	memset(a->rom, 0xFF, size < 0x1000 ? 0x1000 : size);
	memcpy(a->rom, game->data, size);
	a->romSize = (uint32_t) size;
	for (int i = 0; i < 8; i++) {
		a->map[i] = 0xFFFFFFFFu;
	}
	if (size >= 0xA000) {
		// Bounty Bob Strikes Back: two banked 4K windows over 16K each, and 8K fixed
		// Dumps come in two orders: the fixed 8K last or first. The start address at $BFFE says which.
		a->bountyBob = true;
		uint16_t start = a->rom[0x9FFE] | a->rom[0x9FFF] << 8;
		a->bobBase = start >= 0x8000 && start < 0xC000 ? 0 : 0x2000;
		uint32_t fixed = a->bobBase ? 0 : 0x8000;
		a->map[0] = a->bobBase;
		a->map[1] = a->bobBase + 0x4000;
		a->map[4] = a->map[6] = fixed;
		a->map[5] = a->map[7] = fixed + 0x1000;
	} else if (size > 0x4000) {
		for (int i = 0; i < 8; i++) {
			a->map[i] = (uint32_t) (i * 0x1000) % (uint32_t) size;
		}
	} else if (size > 0x2000) {
		// 16K is either one chip, the same at $4000 and $8000, or two 8K chips each showing twice.
		// The code tells which: its subroutine calls only make sense one way.
		int one = fit(a->rom, false), both = fit(a->rom, true);
		bool two = both > one;
		const char* chips = game->option ? game->option("a52_chips") : NULL;
		if (chips) {
			two = chips[0] == '2';
		}
		if (getenv("ATR_DEBUG")) {
			fprintf(stderr, "fits one chip %d, two %d\n", one, both);
		}
		for (int i = 0; i < 8; i++) {
			a->map[i] = two ? (uint32_t) ((i >> 2) * 0x2000 + (i & 1) * 0x1000) : (uint32_t) ((i & 3) * 0x1000);
		}
	} else {
		uint32_t mask = size > 0x1000 ? 0x1FFF : 0x0FFF;
		for (int i = 0; i < 8; i++) {
			a->map[i] = (uint32_t) (i * 0x1000) & mask;
		}
	}
	blipInit(&a->blip, 1789772.5, ATR_SAMPLE_RATE);
	makeColors(a);
	for (int i = 0; i < 4; i++) {
		a->pokey.pot[i * 2] = a->pokey.pot[i * 2 + 1] = 114;
	}
	power(a);
	return a;
}

static void destroy(void* console) {
	struct A52* a = console;
	if (getenv("ATR_DEBUG")) {
		fprintf(stderr, "size %X%s\n", a->romSize, a->cpu.jammed ? ", CPU jammed" : "");
	}
	free(a->rom);
	free(a);
}

static void reset(void* console, bool hard) {
	struct A52* a = console;
	if (hard) {
		power(a);
	} else {
		a52CpuReset(a, &a->cpu);
	}
}

static void run(void* console, const struct AtrInput* input) {
	struct A52* a = console;
	a->input = *input;
	updateInput(a);
	a->frameDone = false;
	while (!a->frameDone) {
		a52CpuStep(a, &a->cpu);
	}
	blipEnd(&a->blip, LINES * LINE_CYCLES);
}

static void video(void* console, struct AtrVideo* v) {
	struct A52* a = console;
	// The middle 336 of the 384 pixels: what a television shows
	v->pixels = a->pixels + 24;
	v->width = 336;
	v->height = HEIGHT;
	v->pitch = WIDTH;
	v->aspect = 4.0 / 3.0;
}

static int audio(void* console, int16_t* samples, int max) {
	struct A52* a = console;
	return blipRead(&a->blip, samples, max);
}

static double fps(void* console) {
	return 1789772.5 / LINE_CYCLES / LINES;
}

static size_t stateSize(void* console) {
	return sizeof(struct A52);
}

static bool stateSave(void* console, uint8_t* data) {
	memcpy(data, console, sizeof(struct A52));
	return true;
}

static bool stateLoad(void* console, const uint8_t* data, size_t size) {
	struct A52* a = console;
	if (size != sizeof(struct A52)) {
		return false;
	}
	uint8_t* rom = a->rom;
	memcpy(a, data, sizeof(*a));
	a->rom = rom;
	return true;
}

static uint8_t* memory(void* console, enum AtrMemory which, size_t* size) {
	struct A52* a = console;
	if (which != ATR_MEMORY_RAM) {
		return NULL;
	}
	*size = sizeof(a->ram);
	return a->ram;
}

const struct AtrCore a52Core = {
	.system = ATR_5200, .name = "Atari 5200", .create = create, .destroy = destroy, .reset = reset, .run = run,
	.video = video, .audio = audio, .fps = fps, .stateSize = stateSize, .stateSave = stateSave,
	.stateLoad = stateLoad, .memory = memory,
};
