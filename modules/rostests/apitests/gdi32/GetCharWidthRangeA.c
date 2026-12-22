/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The A functions that take a range of character codes write one result per code of the range
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * GetCharWidthA, GetCharWidth32A, GetCharWidthFloatA, GetCharABCWidthsA and GetCharABCWidthsFloatA get the range
 * iFirstChar..iLastChar and a buffer for iLastChar - iFirstChar + 1 results. Asserted: each call that succeeds writes
 * exactly that many results, and the memory after them is left as it was; for a font of an ANSI charset with a single
 * byte range, and for a font realized for a double-byte charset with a single-byte range and a range of double-byte
 * codes of one lead byte.
 */

#include "precomp.h"

#define CANARY_ITEMS 8

/* one result is ResultSize bytes; the buffer has Count results and CANARY_ITEMS more, all filled with Fill first */
static void CheckRange(HDC hdc, const char *What, UINT First, UINT Last)
{
    UINT Count = Last - First + 1, Size, i, Call;
    BYTE *Buffer;
    BOOL Ret;

    for (Call = 0; Call < 5; Call++)
    {
        static const char *Names[] = { "GetCharWidthA", "GetCharWidth32A", "GetCharWidthFloatA", "GetCharABCWidthsA",
                                       "GetCharABCWidthsFloatA" };
        UINT ResultSize = Call < 2 ? sizeof(INT) : Call == 2 ? sizeof(FLOAT) : Call == 3 ? sizeof(ABC) : sizeof(ABCFLOAT);
        UINT Written = 0, CanaryOk = 1;

        Size = (Count + CANARY_ITEMS) * ResultSize;
        Buffer = HeapAlloc(GetProcessHeap(), 0, Size);
        if (!Buffer)
        {
            skip("%s: no memory\n", What);
            return;
        }
        memset(Buffer, 0xA5, Size);
        switch (Call)
        {
            case 0: Ret = GetCharWidthA(hdc, First, Last, (LPINT)Buffer); break;
            case 1: Ret = GetCharWidth32A(hdc, First, Last, (LPINT)Buffer); break;
            case 2: Ret = GetCharWidthFloatA(hdc, First, Last, (PFLOAT)Buffer); break;
            case 3: Ret = GetCharABCWidthsA(hdc, First, Last, (LPABC)Buffer); break;
            default: Ret = GetCharABCWidthsFloatA(hdc, First, Last, (LPABCFLOAT)Buffer); break;
        }
        ok(Ret, "%s, %s(%x, %x) failed\n", What, Names[Call], First, Last);
        if (Ret)
        {
            /* every result of the range is written (none of them keeps the fill pattern in all of its bytes) */
            for (i = 0; i < Count; i++)
            {
                UINT j;
                for (j = 0; j < ResultSize; j++)
                {
                    if (Buffer[i * ResultSize + j] != 0xA5)
                        break;
                }
                if (j < ResultSize)
                    Written++;
            }
            for (i = Count * ResultSize; i < Size; i++)
            {
                if (Buffer[i] != 0xA5)
                    CanaryOk = 0;
            }
            ok(Written == Count, "%s, %s(%x, %x): %u of %u results written\n", What, Names[Call], First, Last,
               Written, Count);
            ok(CanaryOk, "%s, %s(%x, %x): the memory after the %u results was changed\n", What, Names[Call], First,
               Last, Count);
        }
        HeapFree(GetProcessHeap(), 0, Buffer);
    }
}

static void TestCharset(BYTE CharSet, const char *What, UINT DbcsFirst, UINT DbcsLast)
{
    LOGFONTA lf = { 0 };
    HDC hdc = CreateCompatibleDC(NULL);
    HFONT hFont, hOld;
    int Got;

    lf.lfHeight = -16;
    lf.lfCharSet = CharSet;
    hFont = CreateFontIndirectA(&lf);
    ok(hFont != NULL, "%s: CreateFontIndirectA failed\n", What);
    hOld = SelectObject(hdc, hFont);
    Got = GetTextCharset(hdc);
    if (Got != CharSet)
    {
        skip("%s: no font of charset %u here (got %d)\n", What, CharSet, Got);
    }
    else
    {
        CheckRange(hdc, What, 0x20, 0x7e);
        CheckRange(hdc, What, 0x00, 0xff);
        if (DbcsFirst)
            CheckRange(hdc, What, DbcsFirst, DbcsLast);
    }
    SelectObject(hdc, hOld);
    DeleteObject(hFont);
    DeleteDC(hdc);
}

START_TEST(GetCharWidthRangeA)
{
    TestCharset(ANSI_CHARSET, "ANSI_CHARSET", 0, 0);
    TestCharset(SHIFTJIS_CHARSET, "SHIFTJIS_CHARSET", 0x8240, 0x82f0);
    TestCharset(GB2312_CHARSET, "GB2312_CHARSET", 0xb0a1, 0xb0fe);
}
