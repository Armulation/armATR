/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQ_ATR_MD5_H
#define ARQ_ATR_MD5_H

#include <stddef.h>
#include <stdint.h>

// MD5 (RFC 1321), for looking games up in tables keyed by it
void md5(const uint8_t* data, size_t size, uint8_t digest[16]);

#endif
