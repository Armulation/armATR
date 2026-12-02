/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "atr.h"

#include <stdio.h>

// The Atari 2600: not written yet.

static void* create(const struct AtrGame* game, char* error, size_t errorSize) {
	(void) game;
	snprintf(error, errorSize, "the Atari 2600 is not written yet");
	return NULL;
}

const struct AtrCore a26Core = { .system = ATR_2600, .name = "Atari 2600", .create = create };
