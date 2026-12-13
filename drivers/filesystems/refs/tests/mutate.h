/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#pragma once
#include <stdint.h>
#include <string.h>

static uint32_t NextValue(uint32_t *State)
{
    *State ^= *State << 13;
    *State ^= *State >> 17;
    *State ^= *State << 5;
    return *State;
}

static unsigned MutationTargets(const unsigned char *Image, uint32_t Size, uint32_t *Targets)
{
    unsigned Count = 1;
    uint32_t Pos;
    Targets[0] = 0;
    for (Pos = 4096; Pos < Size - 4096 && Count < 4096; Pos += 4096)
        if (!memcmp(Image + Pos, "MSB+", 4) || !memcmp(Image + Pos, "SUPB", 4) ||
            !memcmp(Image + Pos, "CHKP", 4) || !memcmp(Image + Pos, "\x01\x00\x00\x00", 4))
            Targets[Count++] = Pos;
    return Count;
}

static void Mutate(unsigned char *Image, uint32_t Size, const uint32_t *Targets,
                   unsigned Count, uint32_t Seed)
{
    uint32_t State = Seed * 2654435761u;
    unsigned Changes = 1 + NextValue(&State) % 5;
    while (Changes--)
    {
        uint32_t Offset = Targets[NextValue(&State) % Count];
        unsigned Length = 1 + NextValue(&State) % 24, Index;
        if (!(NextValue(&State) % 6))
            Offset = NextValue(&State) % (Size - 4096);
        Offset += NextValue(&State) % ((Seed & 1) ? 256 : 4000);
        for (Index = 0; Index < Length; Index++)
            Image[Offset + Index] ^= 1 + NextValue(&State) % 255;
    }
}
