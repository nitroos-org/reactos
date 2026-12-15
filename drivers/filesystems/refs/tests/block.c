/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include "../lz4.h"
#include <assert.h>
#include <string.h>

int main(void)
{
    unsigned char Output[282];
    unsigned char Block[] = {0x2f, 'a', 'b', 2, 0, 255, 1, 0x50, '1', '2', '3', '4', '5'};
    unsigned char Literals[] = {0xf0, 0, 'a','b','c','d','e','f','g','h','i','j','k','l','m','n','o'};
    size_t Index;

    assert(RefsDecodeBlock(Literals, sizeof(Literals), Output, 15));
    assert(!memcmp(Output, Literals + 2, 15));
    assert(RefsDecodeBlock(Block, sizeof(Block), Output, sizeof(Output)));
    for (Index = 0; Index < 277; ++Index)
        assert(Output[Index] == "ab"[Index % 2]);
    assert(!memcmp(Output + 277, "12345", 5));
    for (Index = 0; Index < sizeof(Block); ++Index)
        assert(!RefsDecodeBlock(Block, Index, Output, sizeof(Output)));
    for (Index = 0; Index < sizeof(Output); ++Index)
        assert(!RefsDecodeBlock(Block, sizeof(Block), Output, Index));
    Block[3] = 0;
    assert(!RefsDecodeBlock(Block, sizeof(Block), Output, sizeof(Output)));
    Block[3] = 3;
    assert(!RefsDecodeBlock(Block, sizeof(Block), Output, sizeof(Output)));
    return 0;
}
