/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "atr.h"

#include <stdio.h>

// The Atari 7800: not written yet.

static void* create(const struct AtrGame* game, char* error, size_t errorSize) {
	(void) game;
	snprintf(error, errorSize, "the Atari 7800 is not written yet");
	return NULL;
}

const struct AtrCore a78Core = { .system = ATR_7800, .name = "Atari 7800", .create = create };
