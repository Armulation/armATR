/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "atr.h"

#include <ctype.h>
#include <string.h>

static bool hasExtension(const char* name, const char* extension) {
	const char* dot = name ? strrchr(name, '.') : NULL;
	if (!dot) {
		return false;
	}
	for (dot++; *dot && *extension; dot++, extension++) {
		if (tolower((unsigned char) *dot) != *extension) {
			return false;
		}
	}
	return !*dot && !*extension;
}

const struct AtrCore* atrCoreFor(const uint8_t* data, size_t size, const char* name) {
	// What the file says it is comes first: an .a78 or .lnx header
	if (size >= 128 && !memcmp(data + 1, "ATARI7800", 9)) {
		return &a78Core;
	}
	if (size >= 64 && !memcmp(data, "LYNX", 4)) {
		return &lynxCore;
	}
	if (hasExtension(name, "a78")) {
		return &a78Core;
	}
	if (hasExtension(name, "lnx") || hasExtension(name, "lyx") || hasExtension(name, "o") || hasExtension(name, "bll")) {
		return &lynxCore;
	}
	if (hasExtension(name, "a52")) {
		return &a52Core;
	}
	if (hasExtension(name, "a26") || hasExtension(name, "bin") || hasExtension(name, "rom")
		|| hasExtension(name, "elf") || hasExtension(name, "ace") || hasExtension(name, "cdf")) {
		return &a26Core;
	}
	return NULL;
}
