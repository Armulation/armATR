/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "md5.h"

#include <math.h>
#include <string.h>

static uint32_t rotate(uint32_t x, int n) {
	return x << n | x >> (32 - n);
}

void md5(const uint8_t* data, size_t size, uint8_t digest[16]) {
	static const uint8_t shifts[64] = { 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9,
		14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21,
		6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21 };
	uint32_t k[64];
	for (int i = 0; i < 64; i++) {
		k[i] = (uint32_t) (fabs(sin(i + 1.0)) * 4294967296.0);
	}
	uint32_t h[4] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476 };
	size_t blocks = (size + 8) / 64 + 1;
	for (size_t b = 0; b < blocks; b++) {
		uint8_t block[64];
		for (int i = 0; i < 64; i++) {
			size_t at = b * 64 + i;
			if (at < size) {
				block[i] = data[at];
			} else if (at == size) {
				block[i] = 0x80;
			} else {
				block[i] = 0;
			}
		}
		if (b == blocks - 1) {
			uint64_t bits = (uint64_t) size * 8;
			for (int i = 0; i < 8; i++) {
				block[56 + i] = (uint8_t) (bits >> (8 * i));
			}
		}
		uint32_t m[16];
		for (int i = 0; i < 16; i++) {
			m[i] = block[i * 4] | block[i * 4 + 1] << 8 | block[i * 4 + 2] << 16 | (uint32_t) block[i * 4 + 3] << 24;
		}
		uint32_t a = h[0], bb = h[1], c = h[2], d = h[3];
		for (int i = 0; i < 64; i++) {
			uint32_t f;
			int g;
			if (i < 16) {
				f = (bb & c) | (~bb & d);
				g = i;
			} else if (i < 32) {
				f = (d & bb) | (~d & c);
				g = (5 * i + 1) & 15;
			} else if (i < 48) {
				f = bb ^ c ^ d;
				g = (3 * i + 5) & 15;
			} else {
				f = c ^ (bb | ~d);
				g = (7 * i) & 15;
			}
			uint32_t t = d;
			d = c;
			c = bb;
			bb = bb + rotate(a + f + k[i] + m[g], shifts[i]);
			a = t;
		}
		h[0] += a;
		h[1] += bb;
		h[2] += c;
		h[3] += d;
	}
	for (int i = 0; i < 4; i++) {
		for (int j = 0; j < 4; j++) {
			digest[i * 4 + j] = (uint8_t) (h[i] >> (8 * j));
		}
	}
}
