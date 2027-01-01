/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     BSTR functions with a length that is larger than the largest block of the heap
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <oleauto.h>

START_TEST(BstrSizeLimit)
{
    BSTR String, Old;
    UINT Bytes, Length;
    INT Result;

    /* Every one of these lengths must be refused, none asks for memory. The first ones are those whose block would have
       0x80000000 bytes. */
    for (Bytes = 0x7ffffff0; Bytes != 0x80000020; Bytes++)
    {
        String = SysAllocStringByteLen(NULL, Bytes);
        ok(String == NULL, "SysAllocStringByteLen(%x) returned %p\n", Bytes, String);
    }

    /* the last 64 lengths, in bytes */
    for (Bytes = 0xffffffc0; Bytes != 0; Bytes++)
    {
        String = SysAllocStringByteLen(NULL, Bytes);
        ok(String == NULL, "SysAllocStringByteLen(%x) returned %p\n", Bytes, String);
    }

    Old = String = SysAllocString(L"abc");
    ok(String != NULL, "SysAllocString failed\n");
    if (!String)
        return;

    for (Length = 0x3ffffff8; Length != 0x40000010; Length++)
        ok(SysAllocStringLen(NULL, Length) == NULL, "SysAllocStringLen(%x) returned a string\n", Length);

    for (Length = 0x7fffffe0; Length != 0x80000010; Length++)
    {
        ok(SysAllocStringLen(NULL, Length) == NULL, "SysAllocStringLen(%x) returned a string\n", Length);

        Result = SysReAllocStringLen(&String, NULL, Length);
        ok(Result == 0, "SysReAllocStringLen(%x) returned %d\n", Length, Result);
        ok(String == Old, "SysReAllocStringLen(%x): the string moved from %p to %p\n", Length, Old, String);
        if (String != Old)
            return;
    }
    ok(SysStringLen(String) == 3, "length %u\n", SysStringLen(String));
    ok(!memcmp(String, L"abc", 4 * sizeof(WCHAR)), "the text has changed\n");

    /* the string can still be used */
    Result = SysReAllocStringLen(&String, L"abcdef", 6);
    ok(Result == 1, "SysReAllocStringLen returned %d\n", Result);
    ok(SysStringLen(String) == 6 && !memcmp(String, L"abcdef", 7 * sizeof(WCHAR)), "wrong text\n");
    SysFreeString(String);
}
