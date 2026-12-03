/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "riot.h"

#include <string.h>

void riotReset(struct Riot* r) {
	uint8_t inA = r->inA, inB = r->inB;
	uint8_t ram[128];
	memcpy(ram, r->ram, sizeof(ram));
	memset(r, 0, sizeof(*r));
	memcpy(r->ram, ram, sizeof(ram));
	r->inA = inA;
	r->inB = inB;
	// The timer runs from power on at the 1024 interval with whatever it held
	r->shift = 10;
	r->timer = 0xAA;
	r->sub = 1023;
	r->lastA = riotPinsA(r);
}

void riotClock(struct Riot* r) {
	r->wrapped = false;
	// The prescaler never stops; past zero the timer ignores it and counts every cycle
	bool tick = !r->sub;
	r->sub = tick ? (uint16_t) ((1u << r->shift) - 1) : (uint16_t) (r->sub - 1);
	if ((tick || r->expired) && !r->timer--) {
		r->flags |= 0x80;
		r->expired = true;
		r->wrapped = true;
	}
}

static void edge(struct Riot* r) {
	uint8_t now = riotPinsA(r);
	if ((now ^ r->lastA) & 0x80 && (bool) (now & 0x80) == r->edgeRising) {
		r->flags |= 0x40;
	}
	r->lastA = now;
}

void riotInputA(struct Riot* r, uint8_t value) {
	r->inA = value;
	edge(r);
}

uint8_t riotRead(struct Riot* r, uint16_t address) {
	if (address & 4) {
		if (address & 1) {
			// INSTAT: reading clears the edge flag
			uint8_t flags = r->flags;
			r->flags &= ~0x40;
			return flags;
		}
		// INTIM: the timer goes back to its interval, and its flag clears unless it was set in
		// this very cycle
		uint8_t value = r->timer;
		if (!r->wrapped) {
			r->flags &= ~0x80;
		}
		if (!r->wrapped) {
			r->expired = false;
		}
		r->timerIrq = address & 8;
		return value;
	}
	switch (address & 3) {
	case 0:
		return riotPinsA(r);
	case 1:
		return r->ddrA;
	case 2:
		return riotPinsB(r);
	default:
		return r->ddrB;
	}
}

void riotWrite(struct Riot* r, uint16_t address, uint8_t value) {
	if (address & 4) {
		if (address & 0x10) {
			// TIM1T, TIM8T, TIM64T, T1024T: the timer counts once right away, then every interval
			static const uint8_t shifts[4] = { 0, 3, 6, 10 };
			r->timer = value;
			r->shift = shifts[address & 3];
			r->sub = 0;
			r->expired = false;
			r->flags &= ~0x80;
			r->timerIrq = address & 8;
		} else {
			// The edge detector's setup
			r->edgeIrq = address & 2;
			r->edgeRising = address & 1;
		}
		return;
	}
	switch (address & 3) {
	case 0:
		r->outA = value;
		break;
	case 1:
		r->ddrA = value;
		break;
	case 2:
		r->outB = value;
		break;
	default:
		r->ddrB = value;
		break;
	}
	edge(r);
}
