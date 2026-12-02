/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "atr.h"

#include <stdio.h>

// The Atari Lynx: not written yet.

static void* create(const struct AtrGame* game, char* error, size_t errorSize) {
	(void) game;
	snprintf(error, errorSize, "the Atari Lynx is not written yet");
	return NULL;
}

const struct AtrCore lynxCore = { .system = ATR_LYNX, .name = "Atari Lynx", .create = create };
