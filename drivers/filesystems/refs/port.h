/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#pragma once
#include "core/refs_env.h"
#ifndef EUCLEAN
#define EUCLEAN 200
#endif
#ifdef _WIN32
static inline void explicit_bzero(void *Buffer, size_t Length)
{
    volatile unsigned char *Bytes = Buffer;
    while (Length--)
        *Bytes++ = 0;
}
#endif
