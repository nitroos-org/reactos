/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#pragma once
#include <stddef.h>

int RefsDecodeBlock(const unsigned char *Source, size_t Length,
                    unsigned char *Output, size_t Capacity);
