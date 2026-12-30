/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IDirectXFile::RegisterTemplates with compressed data: blocks that fit, and ones that do not
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#define COBJMACROS
#include <windef.h>
#include <winbase.h>
#include <objbase.h>
#include <dxfile.h>

#define BLOCK 32768

typedef struct
{
    UINT Length, Expanded;
    UCHAR Data[BLOCK + 6144];
} PACKED_BLOCK;

static HRESULT (WINAPI *s_DirectXFileCreate)(LPDIRECTXFILE *);
static PACKED_BLOCK s_Blocks[2];
static UCHAR s_Plain[2 * BLOCK];

/* MSZIP: bits from the lowest one up, codes from their highest bit down */
static PACKED_BLOCK *s_Zip;
static UINT s_ZipBits;

static void ZipBits(UINT Value, UINT Count)
{
    for (; Count--; Value >>= 1, s_ZipBits++)
    {
        if (s_ZipBits % 8 == 0)
            s_Zip->Data[s_Zip->Length++] = 0;
        s_Zip->Data[s_Zip->Length - 1] |= (Value & 1) << (s_ZipBits % 8);
    }
}

static void ZipCode(UINT Code, UINT Count)
{
    while (Count--)
        ZipBits(Code >> Count, 1);
}

static void ZipStart(PACKED_BLOCK *Block, UINT Expanded)
{
    s_Zip = Block;
    s_ZipBits = 0;
    Block->Expanded = Expanded;
    Block->Length = 2;
    memcpy(Block->Data, "CK", 2);
}

static void ZipStored(const UCHAR *Data, UINT Length, BOOL Last)
{
    ZipBits(Last, 3);
    s_ZipBits = 0;
    ZipBits(Length, 16);
    ZipBits(~Length, 16);
    while (Length--)
        ZipBits(*Data++, 8);
}

/* A template whose text is in both blocks. The last 16 bytes of the first one are the letter a */
static void FillPlain(void)
{
    static const char Start[] = "template T { <3D82AB43-62DA-11cf-AB39-0020AF71E433> DWORD aaaaaaaaaaaaaaaa";
    static const char End[] = "aaaa; }\n";

    memset(s_Plain, ' ', sizeof(s_Plain));
    memcpy(s_Plain + BLOCK - (sizeof(Start) - 1), Start, sizeof(Start) - 1);
    memcpy(s_Plain + BLOCK, End, sizeof(End) - 1);
}

/* Stored bytes, then a block with the fixed codes: a match of 8 bytes that goes 8 back, and the end.
   LongMatch: 9 bytes. Literal: one byte more */
static void MakeFirst(BOOL LongMatch, BOOL Literal)
{
    ZipStart(&s_Blocks[0], BLOCK);
    ZipStored(s_Plain, BLOCK - 8, FALSE);
    ZipBits(1, 1);
    ZipBits(1, 2);
    ZipCode(6 + LongMatch, 7);
    ZipCode(5, 5);
    ZipBits(1, 1);
    if (Literal)
        ZipCode(0x30 + 'a', 8);
    ZipCode(0, 7);
}

static void MakeSecond(UINT Length, BOOL OneMore)
{
    ZipStart(&s_Blocks[1], Length);
    ZipStored(s_Plain + BLOCK, Length, !OneMore);
    if (OneMore)
        ZipStored(s_Plain, 1, TRUE);
}

/* FileSize: what the file says about its size, with 16 bytes for the header.
   Cut: bytes that are missing at the end */
static void Register(int Line, UINT Count, UINT FileSize, UINT Cut, HRESULT Expected)
{
    IDirectXFile *File;
    PUCHAR Data, Out;
    HRESULT hr;
    UINT i;

    Data = HeapAlloc(GetProcessHeap(), 0, 20 + sizeof(s_Blocks));
    memcpy(Data, "xof 0302tzip0032", 16);
    *(UNALIGNED DWORD *)(Data + 16) = FileSize;
    Out = Data + 20;
    for (i = 0; i < Count; i++)
    {
        *(UNALIGNED WORD *)Out = s_Blocks[i].Expanded;
        *(UNALIGNED WORD *)(Out + 2) = s_Blocks[i].Length;
        memcpy(Out + 4, s_Blocks[i].Data, s_Blocks[i].Length);
        Out += 4 + s_Blocks[i].Length;
    }

    hr = s_DirectXFileCreate(&File);
    ok_(__FILE__, Line)(hr == DXFILE_OK, "DirectXFileCreate returned 0x%lx\n", hr);
    if (hr == DXFILE_OK)
    {
        hr = IDirectXFile_RegisterTemplates(File, Data, Out - Data - Cut);
        ok_(__FILE__, Line)(hr == Expected, "RegisterTemplates returned 0x%lx\n", hr);
        IDirectXFile_Release(File);
    }
    HeapFree(GetProcessHeap(), 0, Data);
}

START_TEST(MsZip)
{
    static const UINT Sizes[] = { 0, 15, 16, 17, 16 + BLOCK - 1, 16 + BLOCK, 16 + BLOCK + 99 };
    HMODULE Module;
    UINT i;

    Module = LoadLibraryW(L"d3dxof.dll");
    s_DirectXFileCreate = Module ? (PVOID)GetProcAddress(Module, "DirectXFileCreate") : NULL;
    ok(s_DirectXFileCreate != NULL, "no DirectXFileCreate\n");
    if (!s_DirectXFileCreate)
        return;

    FillPlain();
    MakeFirst(FALSE, FALSE);
    MakeSecond(100, FALSE);
    Register(__LINE__, 2, 16 + BLOCK + 100, 0, DXFILE_OK);
    MakeSecond(BLOCK, FALSE);
    Register(__LINE__, 2, 16 + 2 * BLOCK, 0, DXFILE_OK);
    /* Only the first half of the text */
    Register(__LINE__, 1, 16 + BLOCK, 0, DXFILEERR_PARSEERROR);

    /* A block with one byte more than there is room for: as the first, and behind a good one */
    MakeSecond(BLOCK, TRUE);
    Register(__LINE__, 2, 16 + 2 * BLOCK, 0, DXFILEERR_BADALLOC);
    MakeSecond(100, FALSE);
    for (i = 0; i < 2; i++)
    {
        MakeFirst(i == 0, i == 1);
        Register(__LINE__, 2, 16 + BLOCK + 100, 0, DXFILEERR_BADALLOC);
    }
    MakeFirst(FALSE, FALSE);

    /* The size of the file is smaller than its blocks */
    for (i = 0; i < _countof(Sizes); i++)
    {
        winetest_push_context("size %u", Sizes[i]);
        Register(__LINE__, 2, Sizes[i], 0, DXFILEERR_BADFILETYPE);
        winetest_pop_context();
    }
    /* It is larger */
    Register(__LINE__, 2, 16 + BLOCK + 101, 0, DXFILE_OK);
    Register(__LINE__, 2, 16 + 3 * BLOCK, 0, DXFILE_OK);

    /* The end of the last block is missing */
    Register(__LINE__, 2, 16 + BLOCK + 100, 1, DXFILEERR_BADFILETYPE);
    Register(__LINE__, 2, 16 + BLOCK + 100, 100, DXFILEERR_BADFILETYPE);
    Register(__LINE__, 2, 16 + BLOCK + 100, s_Blocks[1].Length + 2, DXFILEERR_BADFILETYPE);
    /* Its size says so too */
    s_Blocks[1].Length = 50;
    Register(__LINE__, 2, 16 + BLOCK + 100, 0, DXFILEERR_BADALLOC);

    /* Codes of their own, two bytes: two literals with one bit, and
       0: one distance, no match uses it; the parser skips the two zeros  1: three distances that cannot be
       2: a match with the one distance   3: a match with the code that has no distance
       4, 5: the same with 32 distances, of which the first and the last one have a bit; the last two are none */
    for (i = 0; i < 6; i++)
    {
        winetest_push_context("codes %u", i);
        ZipStart(&s_Blocks[0], 2);
        ZipBits(1, 1);
        ZipBits(2, 2);
        ZipBits(i >= 2, 5);             /* 257 or 258 literals and lengths */
        ZipBits(i >= 4 ? 31 : i == 1 ? 2 : 0, 5);     /* distances */
        ZipBits(14, 4);
        ZipBits(0, 3 * 2);
        ZipBits(1, 3);                  /* 18, a run of zeros: code 1 */
        ZipBits(0, 3 * 12);
        ZipBits(i >= 2 ? 2 : 0, 3);     /* 2 */
        ZipBits(0, 3);
        ZipBits(i >= 2 ? 2 : 1, 3);     /* 1 */
        /* The codes are 18: 1, 1: 0; or 18: 0, 1: 10, 2: 11 */
        if (i < 2)
        {
            ZipCode(0, 1);              /* literal 0 has one bit */
            ZipCode(1, 1);
            ZipBits(138 - 11, 7);
            ZipCode(1, 1);
            ZipBits(117 - 11, 7);
            ZipCode(0, 1);              /* the end has one bit */
            ZipCode(0, i ? 3 : 1);
            ZipCode(0, 2);
            ZipCode(1, 1);
        }
        else
        {
            ZipCode(0, 1);              /* 32 zeros */
            ZipBits(32 - 11, 7);
            ZipCode(2, 2);              /* the space has one bit: code 0 */
            ZipCode(0, 1);
            ZipBits(138 - 11, 7);
            ZipCode(0, 1);
            ZipBits(85 - 11, 7);
            ZipCode(3, 2);              /* the end has two: 10 */
            ZipCode(3, 2);              /* length 3 too: 11 */
            ZipCode(2, 2);              /* distance 1 has one bit: 0 */
            if (i >= 4)
            {
                ZipCode(0, 1);
                ZipBits(30 - 11, 7);
                ZipCode(2, 2);
            }
            s_Blocks[0].Expanded = 4;
            ZipCode(0, 1);              /* a space, three more */
            ZipCode(3, 2);
            ZipCode(i == 3 || i == 5, 1);
            ZipCode(2, 2);
        }
        Register(__LINE__, 1, 16 + s_Blocks[0].Expanded, 0, i == 1 || i == 3 || i == 5 ? DXFILEERR_BADALLOC : DXFILE_OK);
        winetest_pop_context();
    }
}
