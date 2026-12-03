/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "atr.h"
#include "common/blip.h"
#include "cpu/m6502.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The Atari Lynx: a 65SC02 with 64K of RAM, Mikey (timers, the display, sound, interrupts) and
// Suzy (the sprite engine, hardware maths, the buttons and the cartridge). Time is the 16 MHz
// crystal's ticks: a CPU cycle is five of them. Timer 0 paces the scan lines and timer 2 counts
// them into frames, so a game sets its own frame rate.

// AtrPort.buttons
enum {
	LYNX_UP = 1, LYNX_DOWN = 2, LYNX_LEFT = 4, LYNX_RIGHT = 8, LYNX_A = 16, LYNX_B = 32, LYNX_OPTION_1 = 64,
	LYNX_OPTION_2 = 128, LYNX_PAUSE = 256
};

enum { WIDTH = 160, HEIGHT = 102, CYCLE_TICKS = 5, SPRITE_TICKS = 3 };

// The eight timers and, after them, the four sound channels, which count the same way
struct Timer {
	uint8_t backup, control, count;
	bool done, lastClock, borrowIn, borrowOut;
	uint64_t last;
	// Sound channels only
	int8_t volume, output;
	uint8_t feedback;
	uint16_t shift;
};

struct Lynx {
	struct M6502 cpu;
	uint8_t ram[0x10000];
	uint8_t boot[0x200];
	uint8_t mapctl;
	uint64_t ticks;
	// Mikey
	struct Timer timer[12];
	uint8_t irqs, dispctl, iodir, iodat, sysctl, serctl;
	uint16_t dispadr, lineAddress;
	uint8_t green[16], bluered[16];
	uint8_t atten[4], mpan, mstereo;
	int line;
	bool frameDone;
	uint64_t frameStart, frameTicks;
	int soundLevel[2];
	// Suzy: its address registers as bytes, the maths registers and the rest
	uint8_t reg[0x30];
	uint32_t abcd, efgh, jklm;
	uint16_t np;
	int signAB, signCD;
	uint8_t sprctl0, sprctl1, sprcoll, sprinit, sprsys, sprgo, busen;
	bool mathWarning, mathCarry, unsafe;
	uint8_t pen[16];
	uint32_t suzyAccesses;
	// The cartridge: a shift register picks the page, a counter the byte within it
	uint8_t* cart;
	uint32_t cartSize, cartMask;
	uint8_t shifter, pageShift;
	uint16_t counter, countMask;
	bool strobe, addressData;
	// The cartridge's serial EEPROM (a 93Cx6): chip select and clock are two of the byte counter's
	// bits, data in and out share the AUDIN pin
	uint16_t eeprom[1024];
	uint8_t eepromBits, eepromState, eepromCount;
	uint32_t eepromShift;
	uint16_t eepromAddress, eepromOut;
	bool eepromClock, eepromDo, eepromWritable, eepromWide;
	struct AtrInput input;
	uint32_t pixels[WIDTH * HEIGHT];
	uint32_t palette[16];
	struct Blip blip;
	bool noBoot;
};

static void timerClock(struct Lynx* l, int i);

// --- Sound

static void mix(struct Lynx* l) {
	int level[2] = { 0, 0 };
	for (int i = 0; i < 4; i++) {
		int out = l->timer[8 + i].output;
		// MSTEREO's bits each cut a channel from one ear
		if (!(l->mstereo & (0x10 << i))) {
			level[0] += out;
		}
		if (!(l->mstereo & (0x01 << i))) {
			level[1] += out;
		}
	}
	uint32_t at = (uint32_t) (l->ticks - l->frameStart);
	for (int side = 0; side < 2; side++) {
		int value = level[side] * 40;
		if (value != l->soundLevel[side]) {
			blipDelta(&l->blip, side, at, value - l->soundLevel[side]);
			l->soundLevel[side] = value;
		}
	}
}

// A channel's counter ran out: its 12-bit shift register steps, fed by the exclusive-or of the
// taps FEEDBACK (and bit 7 of the control register) picks, and the output follows the new bit
static void soundStep(struct Lynx* l, struct Timer* t) {
	static const uint8_t taps[8] = { 0, 1, 2, 3, 4, 5, 10, 11 };
	unsigned parity = 0;
	for (int i = 0; i < 8; i++) {
		if (t->feedback >> i & 1) {
			parity ^= t->shift >> taps[i] & 1;
		}
	}
	if (t->control & 0x80) {
		parity ^= t->shift >> 7 & 1;
	}
	t->shift = (t->shift << 1 | (parity ^ 1)) & 0xFFF;
	if (t->control & 0x20) {
		// Integrate: the volume is added or taken away each step
		int out = t->output + (t->shift & 1 ? t->volume : -t->volume);
		t->output = out > 127 ? 127 : out < -128 ? -128 : out;
	} else {
		t->output = t->shift & 1 ? t->volume : -t->volume;
	}
	mix(l);
}

// --- The display

static void makePalette(struct Lynx* l) {
	for (int i = 0; i < 16; i++) {
		uint32_t r = l->bluered[i] & 15, g = l->green[i] & 15, b = l->bluered[i] >> 4;
		l->palette[i] = r * 17 << 16 | g * 17 << 8 | b * 17;
	}
}

// Timer 0 ran out: a scan line. The first three of a frame are blank; then 102 lines of 80 bytes.
static void scanLine(struct Lynx* l) {
	if (l->line == 3) {
		l->lineAddress = l->dispadr;
	}
	if (l->line >= 3 && l->line < 3 + HEIGHT) {
		uint32_t* out = l->pixels + (size_t) (l->line - 3) * WIDTH;
		if (l->dispctl & 1) {
			bool flip = l->dispctl & 2;
			for (int x = 0; x < 80; x++) {
				uint8_t byte = l->ram[(uint16_t) (flip ? l->lineAddress - x : l->lineAddress + x)];
				if (flip) {
					out[x * 2] = l->palette[byte & 15];
					out[x * 2 + 1] = l->palette[byte >> 4];
				} else {
					out[x * 2] = l->palette[byte >> 4];
					out[x * 2 + 1] = l->palette[byte & 15];
				}
			}
			l->lineAddress += flip ? -80 : 80;
		} else {
			for (int x = 0; x < WIDTH; x++) {
				out[x] = l->palette[0];
			}
		}
	}
	l->line++;
}

// --- Timers

static void timerUnderflow(struct Lynx* l, int i) {
	struct Timer* t = &l->timer[i];
	t->done = true;
	t->borrowOut = true;
	t->count = t->control & 0x10 ? t->backup : 0;
	if (i < 8) {
		// Timer 4 is the serial port's clock and interrupts through it
		if ((t->control & 0x80) && i != 4) {
			l->irqs |= 1 << i;
		}
		if (i == 0) {
			scanLine(l);
		} else if (i == 2) {
			l->line = 0;
			l->frameDone = true;
		}
	} else {
		soundStep(l, t);
	}
	// The chains: 0 to 2 to 4, and 1 to 3, 5, 7 and the four sound channels, back to 1
	static const int8_t next[12] = { 2, 3, 4, 5, -1, 7, -1, 8, 9, 10, 11, 1 };
	int linked = next[i];
	if (linked >= 0 && (l->timer[linked].control & 7) == 7) {
		timerClock(l, linked);
	}
}

static void timerClock(struct Lynx* l, int i) {
	struct Timer* t = &l->timer[i];
	if (!(t->control & 8) || (t->done && !(t->control & 0x10))) {
		return;
	}
	t->borrowOut = false;
	if (t->count == 0) {
		timerUnderflow(l, i);
	} else {
		t->count--;
	}
}

// Brings the timers with their own clocks up to now
static void timers(struct Lynx* l) {
	for (int i = 0; i < 12; i++) {
		struct Timer* t = &l->timer[i];
		unsigned select = t->control & 7;
		if (select == 7 || !(t->control & 8)) {
			t->last = l->ticks;
			continue;
		}
		uint64_t period = (uint64_t) 16 << select;
		while (l->ticks - t->last >= period) {
			t->last += period;
			timerClock(l, i);
		}
	}
	l->cpu.irq = l->irqs;
}

// --- Suzy

static inline uint16_t reg16(const struct Lynx* l, int at) {
	return l->reg[at] | l->reg[at + 1] << 8;
}

static inline void setReg16(struct Lynx* l, int at, uint16_t value) {
	l->reg[at] = value;
	l->reg[at + 1] = value >> 8;
}

enum {
	TMPADR = 0x00, TILTACUM = 0x02, HOFF = 0x04, VOFF = 0x06, VIDBAS = 0x08, COLLBAS = 0x0A, VIDADR = 0x0C,
	COLLADR = 0x0E, SCBNEXT = 0x10, SPRDLINE = 0x12, HPOSSTRT = 0x14, VPOSSTRT = 0x16, SPRHSIZ = 0x18, SPRVSIZ = 0x1A,
	STRETCH = 0x1C, TILT = 0x1E, SPRDOFF = 0x20, SPRVPOS = 0x22, COLLOFF = 0x24, VSIZACUM = 0x26, HSIZOFF = 0x28,
	VSIZOFF = 0x2A, SCBADR = 0x2C, PROCADR = 0x2E
};

static inline uint8_t suzyRam(struct Lynx* l, uint16_t address) {
	l->suzyAccesses++;
	return l->ram[address];
}

// A sprite's data line, read a few bits at a time
struct Bits {
	uint16_t address;
	uint32_t shift;
	int have, left;
};

static unsigned bits(struct Lynx* l, struct Bits* b, int count) {
	if (b->left < count) {
		return 0;
	}
	b->left -= count;
	while (b->have < count) {
		b->shift = b->shift << 8 | suzyRam(l, b->address++);
		b->have += 8;
	}
	b->have -= count;
	return b->shift >> b->have & ((1u << count) - 1);
}

struct Sprite {
	int type, bpp, collision;
	bool collide, literal, everOn;
	uint8_t hit;
};

static void pixel(struct Lynx* l, struct Sprite* s, int x, int y, uint8_t pen) {
	if (x < 0 || x >= WIDTH || y < 0 || y >= HEIGHT) {
		return;
	}
	// Which pens draw, and which are seen by collisions, by the kind of sprite
	bool draw, hits;
	switch (s->type) {
	case 0:
		draw = true;
		hits = pen != 0x0E;
		break;
	case 1:
		draw = true;
		hits = false;
		break;
	case 2:
		draw = pen != 0 && pen != 0x0E && pen != 0x0F;
		hits = pen != 0 && pen != 0x0E;
		break;
	case 3:
		draw = pen != 0 && pen != 0x0F;
		hits = pen != 0;
		break;
	case 5:
		draw = pen != 0;
		hits = false;
		break;
	case 6:
	case 7:
		draw = pen != 0;
		hits = pen != 0 && pen != 0x0E;
		break;
	default:
		draw = hits = pen != 0;
		break;
	}
	s->everOn = true;
	uint16_t offset = y * 80 + (x >> 1);
	if (draw) {
		uint16_t at = reg16(l, VIDBAS) + offset;
		uint8_t byte = l->ram[at];
		uint8_t old = x & 1 ? byte & 15 : byte >> 4;
		uint8_t value = s->type == 6 ? old ^ pen : pen;
		l->ram[at] = x & 1 ? (byte & 0xF0) | value : (byte & 0x0F) | value << 4;
		l->suzyAccesses += s->type == 6 ? 2 : 1;
	}
	if (hits && s->collide) {
		// The collision buffer holds the number of the last sprite at each pixel; a sprite
		// remembers the highest number it lands on
		uint16_t at = reg16(l, COLLBAS) + offset;
		uint8_t byte = l->ram[at];
		if (s->type != 0) {
			uint8_t old = x & 1 ? byte & 15 : byte >> 4;
			if (old > s->hit) {
				s->hit = old;
			}
		}
		l->ram[at] = x & 1 ? (byte & 0xF0) | s->collision : (byte & 0x0F) | s->collision << 4;
		l->suzyAccesses += 2;
	}
}

// Draws the list of sprites SCBNEXT heads, as SPRGO starts it
static void sprites(struct Lynx* l) {
	l->suzyAccesses = 0;
	int guard = 0;
	while (reg16(l, SCBNEXT) >> 8 && guard++ < 4096) {
		uint16_t scb = reg16(l, SCBNEXT);
		setReg16(l, SCBADR, scb);
		l->sprctl0 = suzyRam(l, scb);
		l->sprctl1 = suzyRam(l, scb + 1);
		l->sprcoll = suzyRam(l, scb + 2);
		setReg16(l, SCBNEXT, suzyRam(l, scb + 3) | suzyRam(l, scb + 4) << 8);
		uint16_t at = scb + 5;
		if (l->sprctl1 & 4) {
			// Skipped
			continue;
		}
		setReg16(l, SPRDLINE, suzyRam(l, at) | suzyRam(l, at + 1) << 8);
		setReg16(l, HPOSSTRT, suzyRam(l, at + 2) | suzyRam(l, at + 3) << 8);
		setReg16(l, VPOSSTRT, suzyRam(l, at + 4) | suzyRam(l, at + 5) << 8);
		at += 6;
		// How much more of the block is loaded: sizes, then stretch, then tilt
		int depth = l->sprctl1 >> 4 & 3;
		if (depth >= 1) {
			setReg16(l, SPRHSIZ, suzyRam(l, at) | suzyRam(l, at + 1) << 8);
			setReg16(l, SPRVSIZ, suzyRam(l, at + 2) | suzyRam(l, at + 3) << 8);
			at += 4;
		}
		if (depth >= 2) {
			setReg16(l, STRETCH, suzyRam(l, at) | suzyRam(l, at + 1) << 8);
			at += 2;
		}
		if (depth >= 3) {
			setReg16(l, TILT, suzyRam(l, at) | suzyRam(l, at + 1) << 8);
			at += 2;
		}
		if (!(l->sprctl1 & 8)) {
			for (int i = 0; i < 8; i++) {
				uint8_t byte = suzyRam(l, at + i);
				l->pen[i * 2] = byte >> 4;
				l->pen[i * 2 + 1] = byte & 15;
			}
		}
		struct Sprite s = { .type = l->sprctl0 & 7, .bpp = (l->sprctl0 >> 6) + 1, .collision = l->sprcoll & 15,
			.collide = !(l->sprcoll & 0x20) && !(l->sprsys & 0x20), .literal = l->sprctl1 & 0x80 };
		// Four quadrants, each drawn outwards from the sprite's origin, starting with the one
		// SPRCTL1 names
		int quadrant = l->sprctl1 & 1 ? (l->sprctl1 & 2 ? 2 : 3) : (l->sprctl1 & 2 ? 1 : 0);
		int firstH = 0, firstV = 0;
		uint16_t data = reg16(l, SPRDLINE);
		bool ended = false;
		setReg16(l, TILTACUM, 0);
		int16_t hposstrt = (int16_t) reg16(l, HPOSSTRT);
		uint16_t hsize = reg16(l, SPRHSIZ), vsize = reg16(l, SPRVSIZ);
		int16_t tiltAccum = 0;
		for (int loop = 0; loop < 4 && !ended; loop++) {
			int hsign = quadrant == 0 || quadrant == 1 ? 1 : -1;
			int vsign = quadrant == 0 || quadrant == 3 ? 1 : -1;
			if (l->sprctl0 & 0x10) {
				vsign = -vsign;
			}
			if (l->sprctl0 & 0x20) {
				hsign = -hsign;
			}
			if (loop == 0) {
				firstH = hsign;
				firstV = vsign;
			}
			int voff = (int16_t) reg16(l, VPOSSTRT) - (int16_t) reg16(l, VOFF);
			// A quadrant drawn the other way starts a line over, so the origin isn't drawn twice
			if (vsign != firstV) {
				voff += vsign;
			}
			uint16_t vaccum = vsign == 1 ? reg16(l, VSIZOFF) : 0;
			if (loop > 0) {
				// The sizes and position start again for each quadrant
				hsize = reg16(l, SPRHSIZ);
				hposstrt = (int16_t) reg16(l, HPOSSTRT);
				tiltAccum = 0;
			}
			for (;;) {
				uint8_t offset = suzyRam(l, data);
				if (offset == 0) {
					ended = true;
					break;
				}
				if (offset == 1) {
					// The end of this quadrant
					data++;
					break;
				}
				uint16_t lineData = data + 1;
				data += offset;
				vaccum += vsize;
				int rows = vaccum >> 8;
				vaccum &= 0xFF;
				for (int row = 0; row < rows; row++) {
					if ((vsign == 1 && voff >= HEIGHT) || (vsign == -1 && voff < 0)) {
						// Off the screen for good
						voff += vsign;
						continue;
					}
					if (voff >= 0 && voff < HEIGHT) {
						int hoff = hposstrt - (int16_t) reg16(l, HOFF);
						if (hsign != firstH) {
							hoff += hsign;
						}
						uint16_t haccum = hsign == 1 ? reg16(l, HSIZOFF) : 0;
						struct Bits b = { .address = lineData, .left = (offset - 1) * 8 };
						// A packed line is runs: a literal or repeat flag and a count; a literal
						// sprite is all pixels
						int run = 0;
						bool repeat = false;
						unsigned value = 0;
						for (;;) {
							if (s.literal) {
								if (b.left < s.bpp) {
									break;
								}
								value = bits(l, &b, s.bpp);
							} else {
								if (run == 0) {
									if (b.left < 5) {
										break;
									}
									bool isLiteral = bits(l, &b, 1);
									run = bits(l, &b, 4);
									if (!isLiteral && run == 0) {
										break;
									}
									run++;
									repeat = !isLiteral;
									if (repeat) {
										value = bits(l, &b, s.bpp);
									}
								}
								if (!repeat) {
									if (b.left < s.bpp) {
										break;
									}
									value = bits(l, &b, s.bpp);
								}
								run--;
							}
							haccum += hsize;
							int width = haccum >> 8;
							haccum &= 0xFF;
							uint8_t pen = l->pen[value & 15];
							for (int w = 0; w < width; w++) {
								pixel(l, &s, hoff, voff, pen);
								hoff += hsign;
							}
						}
					}
					voff += vsign;
					// Stretch and tilt change the size and position line by line
					hsize += reg16(l, STRETCH);
					if (l->sprsys & 0x10) {
						vsize += reg16(l, STRETCH);
					}
					tiltAccum += (int16_t) reg16(l, TILT);
					hposstrt += tiltAccum >> 8;
					tiltAccum &= 0xFF;
				}
			}
			quadrant = (quadrant + 1) & 3;
		}
		if (s.collide && s.type != 1 && s.type != 5) {
			// The highest collision number seen goes into the sprite's block
			uint16_t depository = scb + reg16(l, COLLOFF);
			uint8_t value = (l->ram[depository] & 0xF0) | s.hit;
			if (l->sprgo & 4) {
				value = (value & 0x7F) | (s.everOn ? 0 : 0x80);
			}
			l->ram[depository] = value;
			l->suzyAccesses++;
		} else if (l->sprgo & 4) {
			uint16_t depository = scb + reg16(l, COLLOFF);
			l->ram[depository] = (l->ram[depository] & 0x7F) | (s.everOn ? 0 : 0x80);
		}
	}
	// The CPU is stopped while Suzy has the bus
	l->ticks += (uint64_t) l->suzyAccesses * SPRITE_TICKS;
}

static void multiply(struct Lynx* l) {
	uint16_t ab = l->abcd >> 16, cd = l->abcd & 0xFFFF;
	l->mathWarning = l->mathCarry = false;
	if (l->sprsys & 0x80) {
		// Signed: the operands were made positive as they were written
		l->signAB = 1;
		if (ab & 0x8000) {
			ab = (ab ^ 0xFFFF) + 1;
			l->signAB = -1;
		}
		l->abcd = (uint32_t) ab << 16 | cd;
	}
	uint32_t result = (uint32_t) ab * cd;
	if ((l->sprsys & 0x80) && l->signAB + l->signCD == 0) {
		result = ~result + 1;
	}
	l->efgh = result;
	if (l->sprsys & 0x40) {
		uint64_t sum = (uint64_t) l->jklm + result;
		l->mathCarry = sum >> 32;
		l->jklm = (uint32_t) sum;
	}
}

static void divide(struct Lynx* l) {
	l->mathWarning = l->mathCarry = false;
	if (l->np) {
		l->abcd = l->efgh / l->np;
		l->jklm = l->efgh % l->np;
	} else {
		l->abcd = 0xFFFFFFFF;
		l->jklm = 0;
		l->mathWarning = true;
	}
}

// The EEPROM sees the counter change: bit 7 is its chip select, bit 1 its clock. A command is a
// start bit, two bits of opcode and the address; a read then shifts sixteen bits out, a write
// takes sixteen in.
static void eeprom(struct Lynx* l) {
	bool select = l->counter & 0x80, clock = l->counter & 2;
	bool rising = clock && !l->eepromClock;
	l->eepromClock = clock;
	if (!select) {
		l->eepromState = 0;
		l->eepromDo = true;
		return;
	}
	if (!rising) {
		return;
	}
	bool in = (l->iodir & 0x10) && (l->iodat & 0x10);
	int words = 1 << l->eepromBits;
	switch (l->eepromState) {
	case 0:
		// Waiting for the start bit
		if (in) {
			l->eepromState = 1;
			l->eepromShift = 0;
			l->eepromCount = 2 + l->eepromBits;
		}
		break;
	case 1:
		l->eepromShift = l->eepromShift << 1 | in;
		if (--l->eepromCount == 0) {
			unsigned opcode = l->eepromShift >> l->eepromBits & 3;
			l->eepromAddress = l->eepromShift & (words - 1);
			if (opcode == 2) {
				l->eepromOut = l->eeprom[l->eepromAddress];
				l->eepromState = 2;
				l->eepromCount = 16;
				l->eepromDo = false;
			} else if (opcode == 1) {
				l->eepromState = 3;
				l->eepromShift = 0;
				l->eepromCount = 16;
			} else if (opcode == 3) {
				if (l->eepromWritable) {
					l->eeprom[l->eepromAddress] = 0xFFFF;
				}
				l->eepromState = 4;
			} else {
				// Write enable and disable, and erase all
				unsigned kind = l->eepromAddress >> (l->eepromBits - 2);
				if (kind == 3) {
					l->eepromWritable = true;
				} else if (kind == 0) {
					l->eepromWritable = false;
				} else if (kind == 2 && l->eepromWritable) {
					memset(l->eeprom, 0xFF, sizeof(l->eeprom));
				}
				l->eepromState = 4;
			}
		}
		break;
	case 2:
		l->eepromDo = l->eepromOut & 0x8000;
		l->eepromOut <<= 1;
		if (--l->eepromCount == 0) {
			l->eepromState = 4;
		}
		break;
	case 3:
		l->eepromShift = l->eepromShift << 1 | in;
		if (--l->eepromCount == 0) {
			if (l->eepromWritable) {
				l->eeprom[l->eepromAddress] = l->eepromShift;
			}
			l->eepromDo = true;
			l->eepromState = 4;
		}
		break;
	default:
		l->eepromDo = true;
		break;
	}
}

static uint8_t cartRead(struct Lynx* l) {
	uint32_t address = ((uint32_t) l->shifter << l->pageShift) + (l->counter & l->countMask);
	uint8_t value = l->cart ? l->cart[address & l->cartMask] : 0xFF;
	if (!l->strobe) {
		l->counter = (l->counter + 1) & 0x7FF;
		eeprom(l);
	}
	return value;
}

static void cartStrobe(struct Lynx* l, bool strobe) {
	// The strobe's rising edge shifts the address data bit into the page register; while it is
	// high the byte counter is held at zero
	if (strobe) {
		l->counter = 0;
		eeprom(l);
		if (!l->strobe) {
			l->shifter = l->shifter << 1 | l->addressData;
		}
	}
	l->strobe = strobe;
}

static uint8_t suzyRead(struct Lynx* l, uint8_t at) {
	if (at < 0x30) {
		return l->reg[at];
	}
	switch (at) {
	case 0x52: return l->abcd;
	case 0x53: return l->abcd >> 8;
	case 0x54: return l->abcd >> 16;
	case 0x55: return l->abcd >> 24;
	case 0x56: return l->np;
	case 0x57: return l->np >> 8;
	case 0x60: return l->efgh;
	case 0x61: return l->efgh >> 8;
	case 0x62: return l->efgh >> 16;
	case 0x63: return l->efgh >> 24;
	case 0x6C: return l->jklm;
	case 0x6D: return l->jklm >> 8;
	case 0x6E: return l->jklm >> 16;
	case 0x6F: return l->jklm >> 24;
	case 0x88:
		return 0x01;
	case 0x92:
		return (l->mathWarning ? 0x40 : 0) | (l->mathCarry ? 0x20 : 0) | (l->sprsys & 0x18) | (l->unsafe ? 4 : 0);
	case 0xB0: {
		uint32_t b = l->input.port[0].buttons;
		return (b & LYNX_UP ? 0x80 : 0) | (b & LYNX_DOWN ? 0x40 : 0) | (b & LYNX_LEFT ? 0x20 : 0)
			| (b & LYNX_RIGHT ? 0x10 : 0) | (b & LYNX_OPTION_1 ? 8 : 0) | (b & LYNX_OPTION_2 ? 4 : 0)
			| (b & LYNX_B ? 2 : 0) | (b & LYNX_A ? 1 : 0);
	}
	case 0xB1:
		return l->input.port[0].buttons & LYNX_PAUSE ? 1 : 0;
	case 0xB2:
	case 0xB3:
		return cartRead(l);
	default:
		return 0xFF;
	}
}

static void suzyWrite(struct Lynx* l, uint8_t at, uint8_t value) {
	if (at < 0x30) {
		// Writing a register's low byte clears its high one
		l->reg[at] = value;
		if (!(at & 1)) {
			l->reg[at + 1] = 0;
		}
		return;
	}
	switch (at) {
	case 0x52:
		l->abcd = (l->abcd & 0xFFFF0000) | value;
		break;
	case 0x53:
		l->abcd = (l->abcd & 0xFFFF00FF) | value << 8;
		if (l->sprsys & 0x80) {
			uint16_t cd = l->abcd & 0xFFFF;
			l->signCD = 1;
			if (cd & 0x8000) {
				cd = (cd ^ 0xFFFF) + 1;
				l->signCD = -1;
			}
			l->abcd = (l->abcd & 0xFFFF0000) | cd;
		}
		break;
	case 0x54:
		l->abcd = (l->abcd & 0x0000FFFF) | (uint32_t) value << 16;
		break;
	case 0x55:
		l->abcd = (l->abcd & 0x00FFFFFF) | (uint32_t) value << 24;
		multiply(l);
		break;
	case 0x56:
		l->np = value;
		break;
	case 0x57:
		l->np = (l->np & 0x00FF) | value << 8;
		break;
	case 0x60:
		l->efgh = (l->efgh & 0xFFFF0000) | value;
		break;
	case 0x61:
		l->efgh = (l->efgh & 0xFFFF00FF) | value << 8;
		break;
	case 0x62:
		l->efgh = (l->efgh & 0x0000FFFF) | (uint32_t) value << 16;
		break;
	case 0x63:
		l->efgh = (l->efgh & 0x00FFFFFF) | (uint32_t) value << 24;
		divide(l);
		break;
	case 0x6C:
		l->jklm = (l->jklm & 0xFFFF0000) | value;
		l->mathCarry = false;
		break;
	case 0x6D:
		l->jklm = (l->jklm & 0xFFFF00FF) | value << 8;
		break;
	case 0x6E:
		l->jklm = (l->jklm & 0x0000FFFF) | (uint32_t) value << 16;
		break;
	case 0x6F:
		l->jklm = (l->jklm & 0x00FFFFFF) | (uint32_t) value << 24;
		break;
	case 0x80:
		l->sprctl0 = value;
		break;
	case 0x81:
		l->sprctl1 = value;
		break;
	case 0x82:
		l->sprcoll = value;
		break;
	case 0x83:
		l->sprinit = value;
		break;
	case 0x90:
		l->busen = value;
		break;
	case 0x91:
		l->sprgo = value;
		if ((value & 1) && (l->busen & 1)) {
			sprites(l);
		}
		break;
	case 0x92:
		l->sprsys = value;
		if (value & 4) {
			l->unsafe = false;
		}
		break;
	}
}

// --- Mikey

static uint8_t mikeyRead(struct Lynx* l, uint8_t at) {
	if (at < 0x40) {
		struct Timer* t = &l->timer[at < 0x20 ? at >> 2 : 8 + ((at - 0x20) >> 3)];
		if (at < 0x20) {
			switch (at & 3) {
			case 0:
				return t->backup;
			case 1:
				return t->control;
			case 2:
				return t->count;
			default:
				return (t->done ? 8 : 0) | (t->lastClock ? 4 : 0) | (t->borrowIn ? 2 : 0) | (t->borrowOut ? 1 : 0);
			}
		}
		switch (at & 7) {
		case 0:
			return t->volume;
		case 1:
			return t->feedback;
		case 2:
			return t->output;
		case 3:
			return t->shift;
		case 4:
			return t->backup;
		case 5:
			return t->control;
		case 6:
			return t->count;
		default:
			return (t->shift >> 4 & 0xF0) | (t->done ? 8 : 0) | (t->borrowOut ? 1 : 0);
		}
	}
	switch (at) {
	case 0x40:
	case 0x41:
	case 0x42:
	case 0x43:
		return l->atten[at - 0x40];
	case 0x44:
		return l->mpan;
	case 0x50:
		return l->mstereo;
	case 0x80:
	case 0x81:
		return l->irqs;
	case 0x84:
	case 0x85:
		return 0;
	case 0x88:
		return 0x01;
	case 0x8B:
		// The pins as read: outputs give what was written; of the inputs only AUDIN, the EEPROM's
		// data out, is ever high (the external power pin high would mean the battery is failing)
		return (l->iodat & l->iodir) | (~l->iodir & (l->eepromDo ? 0x10 : 0));
	case 0x8C:
		// The serial port: ready to send, nothing received
		return 0xA0;
	case 0x8D:
		return 0xFF;
	case 0x92:
		return l->dispctl;
	default:
		if (at >= 0xA0 && at < 0xB0) {
			return l->green[at - 0xA0];
		}
		if (at >= 0xB0 && at < 0xC0) {
			return l->bluered[at - 0xB0];
		}
		return 0xFF;
	}
}

static void mikeyWrite(struct Lynx* l, uint8_t at, uint8_t value) {
	if (at < 0x40) {
		struct Timer* t = &l->timer[at < 0x20 ? at >> 2 : 8 + ((at - 0x20) >> 3)];
		int reg = at < 0x20 ? at & 3 : -1;
		if (at >= 0x20) {
			switch (at & 7) {
			case 0:
				t->volume = (int8_t) value;
				return;
			case 1:
				t->feedback = value;
				return;
			case 2:
				t->output = (int8_t) value;
				mix(l);
				return;
			case 3:
				t->shift = (t->shift & 0xF00) | value;
				return;
			case 4:
				reg = 0;
				break;
			case 5:
				reg = 1;
				break;
			case 6:
				reg = 2;
				break;
			default:
				t->shift = (t->shift & 0x0FF) | (value & 0xF0) << 4;
				return;
			}
		}
		switch (reg) {
		case 0:
			t->backup = value;
			break;
		case 1:
			// Bit 6 clears the done flag and isn't kept
			if (value & 0x40) {
				t->done = false;
			}
			t->control = value & ~0x40;
			t->last = l->ticks;
			break;
		case 2:
			t->count = value;
			t->last = l->ticks;
			break;
		default:
			t->done = value & 8;
			t->borrowOut = value & 1;
			break;
		}
		return;
	}
	switch (at) {
	case 0x40:
	case 0x41:
	case 0x42:
	case 0x43:
		l->atten[at - 0x40] = value;
		break;
	case 0x44:
		l->mpan = value;
		break;
	case 0x50:
		l->mstereo = value;
		mix(l);
		break;
	case 0x80:
		l->irqs &= ~value;
		break;
	case 0x81:
		l->irqs |= value;
		break;
	case 0x87:
		l->sysctl = value;
		cartStrobe(l, value & 1);
		break;
	case 0x8A:
		l->iodir = value;
		break;
	case 0x8B:
		l->iodat = value;
		l->addressData = value & 2;
		break;
	case 0x8C:
		l->serctl = value;
		break;
	case 0x92:
		l->dispctl = value;
		break;
	case 0x94:
		l->dispadr = (l->dispadr & 0xFF00) | value;
		break;
	case 0x95:
		l->dispadr = (l->dispadr & 0x00FF) | value << 8;
		break;
	default:
		if (at >= 0xA0 && at < 0xB0) {
			l->green[at - 0xA0] = value;
			makePalette(l);
		} else if (at >= 0xB0 && at < 0xC0) {
			l->bluered[at - 0xB0] = value;
			makePalette(l);
		}
		break;
	}
}

// --- The bus

static inline uint8_t busRead(struct Lynx* l, uint16_t address) {
	l->ticks += CYCLE_TICKS;
	if (address >= 0xFC00) {
		if (address < 0xFD00) {
			if (!(l->mapctl & 1)) {
				return suzyRead(l, address);
			}
		} else if (address < 0xFE00) {
			if (!(l->mapctl & 2)) {
				timers(l);
				return mikeyRead(l, address);
			}
		} else if (address == 0xFFF9) {
			return l->mapctl;
		} else if (address >= 0xFFFA) {
			if (!(l->mapctl & 8)) {
				return l->boot[address & 0x1FF];
			}
		} else if (address < 0xFFF8 && !(l->mapctl & 4)) {
			return l->boot[address & 0x1FF];
		}
	}
	return l->ram[address];
}

static inline void busWrite(struct Lynx* l, uint16_t address, uint8_t value) {
	l->ticks += CYCLE_TICKS;
	if (address >= 0xFC00) {
		if (address < 0xFD00) {
			if (!(l->mapctl & 1)) {
				suzyWrite(l, address, value);
				return;
			}
		} else if (address < 0xFE00) {
			if (!(l->mapctl & 2)) {
				timers(l);
				mikeyWrite(l, address, value);
				return;
			}
		} else if (address == 0xFFF9) {
			l->mapctl = value;
			return;
		}
	}
	// Writes under the ROM reach the RAM
	l->ram[address] = value;
}

#define M6502_BUS struct Lynx
#define M6502_RD(m, a) busRead(m, a)
#define M6502_WR(m, a, v) busWrite(m, a, v)
#define M6502_NAME(x) lynxCpu##x
#define M6502_CMOS 1
#include "cpu/m6502.inc"

static void power(struct Lynx* l) {
	memset(&l->cpu, 0, sizeof(l->cpu));
	memset(l->ram, 0xFF, sizeof(l->ram));
	memset(l->timer, 0, sizeof(l->timer));
	memset(l->reg, 0, sizeof(l->reg));
	l->mapctl = 0;
	l->irqs = 0;
	l->dispctl = 0;
	l->line = 0;
	l->shifter = 0;
	l->counter = 0;
	l->strobe = false;
	l->sprsys = 0;
	l->mstereo = 0;
	l->eepromState = 0;
	l->eepromDo = true;
	l->eepromWritable = false;
	l->cpu.s = 0xFF;
	l->cpu.p = FLAG_I | FLAG_U;
	lynxCpuReset(l, &l->cpu);
}

static void* create(const struct AtrGame* game, char* error, size_t errorSize) {
	const uint8_t* data = game->data;
	size_t size = game->size;
	bool homebrew = size > 10 && data[0] == 0x80 && data[1] == 0x08 && !memcmp(data + 6, "BS93", 4);
	if (!homebrew && (!game->bios || game->biosSize != 0x200)) {
		snprintf(error, errorSize, "the Atari Lynx needs its boot ROM (lynxboot.img, 512 bytes)");
		return NULL;
	}
	struct Lynx* l = calloc(1, sizeof(*l));
	if (!l) {
		return NULL;
	}
	if (game->bios && game->biosSize == 0x200) {
		memcpy(l->boot, game->bios, 0x200);
	}
	unsigned pageSize = 0;
	// Every cartridge gets a 93C46 unless its header names a bigger chip
	l->eepromBits = 6;
	memset(l->eeprom, 0xFF, sizeof(l->eeprom));
	if (size > 64 && !memcmp(data, "LYNX", 4)) {
		static const uint8_t bits[6] = { 6, 6, 8, 8, 10, 10 };
		if ((data[60] & 7) < 6) {
			l->eepromBits = bits[data[60] & 7];
		}
		pageSize = data[4] | data[5] << 8;
		data += 64;
		size -= 64;
	}
	blipInit(&l->blip, 16000000.0, ATR_SAMPLE_RATE);
	makePalette(l);
	power(l);
	if (homebrew) {
		// A program for RAM: loaded where its header says and started there, with the hardware
		// as the boot ROM would leave it
		uint16_t load = data[2] << 8 | data[3];
		uint16_t length = data[4] << 8 | data[5];
		for (size_t i = 10; i < size && i < length; i++) {
			l->ram[(uint16_t) (load + i - 10)] = data[i];
		}
		l->cpu.pc = load;
		l->mapctl = 0;
		l->timer[0].backup = 158;
		l->timer[0].control = 0x18;
		l->timer[2].backup = 104;
		l->timer[2].control = 0x1F;
		l->noBoot = true;
		return l;
	}
	// A cartridge's pages are 256 bytes for each 64K it holds, rounded up to a power of two
	uint32_t rounded = 0x10000;
	while (rounded < size) {
		rounded <<= 1;
	}
	if (!pageSize) {
		pageSize = rounded / 256;
	}
	l->cart = malloc(rounded);
	memset(l->cart, 0xFF, rounded);
	memcpy(l->cart, data, size);
	l->cartSize = rounded;
	l->cartMask = rounded - 1;
	l->pageShift = pageSize >= 2048 ? 11 : pageSize >= 1024 ? 10 : pageSize >= 512 ? 9 : 8;
	l->countMask = (1u << l->pageShift) - 1;
	return l;
}

static void destroy(void* console) {
	struct Lynx* l = console;
	if (getenv("ATR_DEBUG")) {
		fprintf(stderr, "cart %X page shift %d, frame %llu ticks, pc %04X%s\n", l->cartSize, l->pageShift,
			(unsigned long long) l->frameTicks, l->cpu.pc, l->cpu.jammed ? ", CPU jammed" : "");
	}
	if (getenv("ATR_DEBUG")) {
		for (int i = 0; i < 12; i++) {
			fprintf(stderr, "t%d b%02X c%02X n%02X%s ", i, l->timer[i].backup, l->timer[i].control, l->timer[i].count,
				l->timer[i].done ? "d" : "");
		}
		fprintf(stderr, "\nirqs %02X serctl %02X\n", l->irqs, l->serctl);
	}
	free(l->cart);
	free(l);
}

static void reset(void* console, bool hard) {
	struct Lynx* l = console;
	if (!l->noBoot) {
		power(l);
	}
}

static void run(void* console, const struct AtrInput* input) {
	struct Lynx* l = console;
	l->input = *input;
	l->frameDone = false;
	// A frame ends when timer 2 says so; with the display's timers stopped, after a 60th of a
	// second
	static int trace = -1;
	if (trace < 0) {
		trace = getenv("ATR_TRACE") ? atoi(getenv("ATR_TRACE")) : 0;
	}
	while (!l->frameDone && l->ticks - l->frameStart < 16000000 / 50) {
		if (trace > 0) {
			trace--;
			fprintf(stderr, "%04X a%02X x%02X y%02X s%02X p%02X irq%02X map%02X\n", l->cpu.pc, l->cpu.a, l->cpu.x, l->cpu.y,
				l->cpu.s, l->cpu.p, l->irqs, l->mapctl);
		}
		lynxCpuStep(l, &l->cpu);
		timers(l);
	}
	l->frameTicks = l->ticks - l->frameStart;
	blipEnd(&l->blip, (uint32_t) l->frameTicks);
	l->frameStart = l->ticks;
}

static void video(void* console, struct AtrVideo* v) {
	struct Lynx* l = console;
	v->pixels = l->pixels;
	v->width = WIDTH;
	v->height = HEIGHT;
	v->pitch = WIDTH;
	v->aspect = (double) WIDTH / HEIGHT;
}

static int audio(void* console, int16_t* samples, int max) {
	struct Lynx* l = console;
	return blipRead(&l->blip, samples, max);
}

static double fps(void* console) {
	struct Lynx* l = console;
	return l->frameTicks ? 16000000.0 / l->frameTicks : 60.0;
}

static size_t stateSize(void* console) {
	return sizeof(struct Lynx);
}

static bool stateSave(void* console, uint8_t* data) {
	memcpy(data, console, sizeof(struct Lynx));
	return true;
}

static bool stateLoad(void* console, const uint8_t* data, size_t size) {
	struct Lynx* l = console;
	if (size != sizeof(struct Lynx)) {
		return false;
	}
	uint8_t* cart = l->cart;
	memcpy(l, data, sizeof(*l));
	l->cart = cart;
	return true;
}

static uint8_t* memory(void* console, enum AtrMemory which, size_t* size) {
	struct Lynx* l = console;
	if (which == ATR_MEMORY_SAVE) {
		*size = (size_t) 2 << l->eepromBits;
		return (uint8_t*) l->eeprom;
	}
	*size = sizeof(l->ram);
	return l->ram;
}

const struct AtrCore lynxCore = {
	.system = ATR_LYNX, .name = "Atari Lynx", .create = create, .destroy = destroy, .reset = reset, .run = run,
	.video = video, .audio = audio, .fps = fps, .stateSize = stateSize, .stateSave = stateSave,
	.stateLoad = stateLoad, .memory = memory,
};
