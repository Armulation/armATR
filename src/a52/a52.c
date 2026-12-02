/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "atr.h"

#include <stdio.h>

// The Atari 5200: not written yet.

static void* create(const struct AtrGame* game, char* error, size_t errorSize) {
	(void) game;
	snprintf(error, errorSize, "the Atari 5200 is not written yet");
	return NULL;
}

const struct AtrCore a52Core = { .system = ATR_5200, .name = "Atari 5200", .create = create };
