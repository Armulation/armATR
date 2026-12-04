/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQ_ATR_THUMB_H
#define ARQ_ATR_THUMB_H

#include <stdbool.h>
#include <stdint.h>

// The ARM7TDMI on 2600 cartridges with a Harmony or Melody board (DPC+, and later CDF and BUS),
// running the Thumb code a game calls into. The 6507 waits for none of it: a call runs to its end
// in one go, between two bus cycles.

struct Thumb {
	// Flash at 0, RAM at $40000000
	const uint8_t* rom;
	uint32_t romSize;
	uint8_t* ram;
	uint32_t ramSize;
	uint32_t r[16];
	bool n, z, c, v;
	// Where the call returns to
	uint32_t exit;
	// Run so far, over all calls
	uint64_t instructions;
	// Set when the code did something the chip can't (an ARM-mode jump, a bad address)
	const char* fault;
	uint32_t faultAddress;
};

// Runs from start (a Thumb address) with the stack at sp until the code returns to lr, which must be
// an address it can't run as Thumb (the board's way back to ARM code). Returns false if it faulted
// or ran past limit instructions.
bool thumbCall(struct Thumb* t, uint32_t start, uint32_t lr, uint32_t sp, uint64_t limit);

#endif
