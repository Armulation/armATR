/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "a8.h"

// The computers' cartridges. A bare image is told by its size: 8K at $A000 and 16K at $8000 are
// Atari's own boards, and anything from 32K up the XEGS board, whose 8K at $8000 is switched by a
// write to $D500 and whose last 8K stays at $A000. A CAR file's header names its board.

enum A8Cart a8CartDetect(const uint8_t* rom, size_t size) {
	(void) rom;
	if (size == 0x800 || size == 0x1000 || size == 0x2000) {
		return A8_CART_8K;
	}
	if (size == 0x4000) {
		return A8_CART_16K;
	}
	if (size >= 0x8000 && size <= 0x100000 && !(size & (size - 1))) {
		return A8_CART_XEGS;
	}
	return A8_CART_NONE;
}

bool a8CartRead(struct A8* a, uint16_t address, uint8_t* value) {
	if (a->cartOff || !a->romSize) {
		return false;
	}
	uint32_t size = a->romSize;
	switch (a->cartKind) {
	case A8_CART_8K:
		if (address < 0xA000) {
			return false;
		}
		*value = a->rom[(address - 0xA000) % size];
		return true;
	case A8_CART_16K:
		*value = a->rom[address - 0x8000];
		return true;
	case A8_CART_XEGS:
	case A8_CART_XEGS_SWITCH: {
		uint32_t banks = size / 0x2000;
		uint32_t bank = address < 0xA000 ? a->cartBank % banks : banks - 1;
		*value = a->rom[bank * 0x2000 + (address & 0x1FFF)];
		return true;
	}
	default:
		return false;
	}
}

void a8CartControl(struct A8* a, uint16_t address, uint8_t value) {
	(void) address;
	switch (a->cartKind) {
	case A8_CART_XEGS:
		a->cartBank = value;
		break;
	case A8_CART_XEGS_SWITCH:
		// Bit 7 takes the cartridge away, leaving RAM
		a->cartBank = value & 0x7F;
		a->cartOff = value & 0x80;
		break;
	default:
		break;
	}
}
