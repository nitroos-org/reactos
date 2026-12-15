/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include "lz4.h"
#include <string.h>

static int
DecodeLength(const unsigned char **Input, size_t *Remaining, size_t *Count, size_t Limit)
{
    unsigned int Extra;

    if (*Count > Limit)
        return 0;
    if (*Count == 15)
    {
        do
        {
            if (!*Remaining)
                return 0;
            Extra = *(*Input)++;
            --*Remaining;
            if (Extra > Limit - *Count)
                return 0;
            *Count += Extra;
        } while (Extra == 255);
    }
    return 1;
}

int
RefsDecodeBlock(const unsigned char *Source, size_t Length,
                unsigned char *Output, size_t Capacity)
{
    size_t Produced = 0, Count, Distance;
    unsigned int Token;

    while (Length)
    {
        Token = *Source++;
        --Length;
        Count = Token >> 4;
        if (!DecodeLength(&Source, &Length, &Count, Capacity - Produced) || Count > Length)
            return 0;
        memcpy(Output + Produced, Source, Count);
        Produced += Count;
        Source += Count;
        Length -= Count;
        if (!Length)
            return Produced == Capacity && (Count >= 5 || Count == Produced);
        if (Length < 2 || Capacity - Produced < 12)
            return 0;
        Distance = Source[0] | (Source[1] << 8);
        Source += 2;
        Length -= 2;
        Count = Token & 15;
        if (!Distance || Distance > Produced ||
            !DecodeLength(&Source, &Length, &Count, Capacity - Produced - 4))
            return 0;
        Count += 4;
        while (Count--)
        {
            Output[Produced] = Output[Produced - Distance];
            ++Produced;
        }
    }
    return 0;
}
