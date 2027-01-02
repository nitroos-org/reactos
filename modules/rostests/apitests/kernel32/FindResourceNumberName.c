/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Resource names and types given as the text "#number"
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * The text belongs to the caller: it is the same after the call, wherever in memory it is, and a heap block can still be
 * freed by its owner. A number of more than 16 bits is refused with ERROR_INVALID_PARAMETER, any other one means the
 * resource ID. The string table of this program (type 6, block 1) is the resource that exists.
 */

#include "precomp.h"

#define LONG_DIGITS 5000
#define TEXT_CHARS (LONG_DIGITS + 2)
#define MARK 0xBEEFCAFE
#define ID(Number) ((const void *)(ULONG_PTR)(Number))
#define STRING_TABLE ID(6)  /* RT_STRING */

typedef enum { OnStack, OnHeap, ReadOnly, PlaceCount } PLACE;
static const char *PlaceNames[PlaceCount] = { "stack", "heap", "read-only" };

static WCHAR LongDigits[TEXT_CHARS];

static const struct
{
    PCWSTR Text;
    int Id;     /* -1: refused */
} Names[] =
{
    { L"#65536", -1 },
    { L"#-1", -1 },
    { LongDigits, -1 },     /* the low 32 bits of 99...9 are all ones */
    { L"#4294967296", 0 },  /* the low 32 bits count */
    { L"#", 0 },
    { L"#0", 0 },
    { L"#1", 1 },
};

static BOOL CALLBACK CountNamesA(HMODULE Module, LPCSTR Type, LPSTR Name, LONG_PTR Param)
{
    ++*(int *)Param;
    return TRUE;
}

static BOOL CALLBACK CountNamesW(HMODULE Module, LPCWSTR Type, LPWSTR Name, LONG_PTR Param)
{
    ++*(int *)Param;
    return TRUE;
}

static BOOL CALLBACK CountLanguagesA(HMODULE Module, LPCSTR Type, LPCSTR Name, WORD Language, LONG_PTR Param)
{
    ++*(int *)Param;
    return TRUE;
}

static BOOL CALLBACK CountLanguagesW(HMODULE Module, LPCWSTR Type, LPCWSTR Name, WORD Language, LONG_PTR Param)
{
    ++*(int *)Param;
    return TRUE;
}

/* The calls: Name and Type are texts or IDs. The result is the resource or the number of callbacks. */
enum { Find, FindEx, EnumNames, EnumLanguages, CallCount };
static const char *CallNames[CallCount] = { "FindResource", "FindResourceEx", "EnumResourceNames", "EnumResourceLanguages" };

static ULONG_PTR Call(int Which, BOOL Wide, const void *Type, const void *Name, DWORD *Error)
{
    ULONG_PTR Result = 0;
    int Count = 0;

    SetLastError(MARK);
    switch (Which)
    {
        case Find:
            Result = (ULONG_PTR)(Wide ? FindResourceW(NULL, Name, Type) : FindResourceA(NULL, Name, Type));
            break;
        case FindEx:
            Result = (ULONG_PTR)(Wide ? FindResourceExW(NULL, Type, Name, 0) : FindResourceExA(NULL, Type, Name, 0));
            break;
        case EnumNames:
            if (Wide ? EnumResourceNamesW(NULL, Type, CountNamesW, (LONG_PTR)&Count)
                     : EnumResourceNamesA(NULL, Type, CountNamesA, (LONG_PTR)&Count))
                Result = Count;
            break;
        case EnumLanguages:
            if (Wide ? EnumResourceLanguagesW(NULL, Type, Name, CountLanguagesW, (LONG_PTR)&Count)
                     : EnumResourceLanguagesA(NULL, Type, Name, CountLanguagesA, (LONG_PTR)&Count))
                Result = Count;
            break;
    }
    *Error = GetLastError();
    return Result;
}

/* AsType: the text is the type, and the name is "#1"'s ID or, with TextToo, a string that no resource has */
static void TestText(PCWSTR Text, int Id, PLACE Place, BOOL Wide, int Which, BOOL AsType, BOOL TextToo)
{
    union { WCHAR W[TEXT_CHARS]; CHAR A[TEXT_CHARS]; } Stack, Copy;
    const void *Other = AsType ? ID(1) : STRING_TABLE;
    SIZE_T Size = (wcslen(Text) + 1) * (Wide ? sizeof(WCHAR) : sizeof(CHAR)), i;
    ULONG_PTR Result, Expected;
    DWORD Error, ExpectedError, Old;
    void *Given;

    for (i = 0; i <= wcslen(Text); i++)
    {
        if (Wide)
            Copy.W[i] = Text[i];
        else
            Copy.A[i] = (CHAR)Text[i];
    }

    if (Place == OnStack)
        Given = &Stack;
    else if (Place == OnHeap)
        Given = HeapAlloc(GetProcessHeap(), 0, Size);
    else
        Given = VirtualAlloc(NULL, Size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!Given)
    {
        skip("no memory\n");
        return;
    }
    memcpy(Given, &Copy, Size);
    if (Place == ReadOnly)
        ok(VirtualProtect(Given, Size, PAGE_READONLY, &Old), "VirtualProtect failed, error %lu\n", GetLastError());

    if (TextToo)
        Other = Wide ? (const void *)L"NoSuchResource" : (const void *)"NoSuchResource";

    Result = Call(Which, Wide, AsType ? Given : Other, AsType ? Other : Given, &Error);
    if (Id < 0)
    {
        Expected = 0;
        ExpectedError = ERROR_INVALID_PARAMETER;
    }
    else
    {
        Expected = Call(Which, Wide, AsType ? ID(Id) : Other, AsType ? Other : ID(Id),
                        &ExpectedError);
    }

#define WHERE "%s%c, %.12S%s as %s%s, %s: "
#define WHAT CallNames[Which], Wide ? 'W' : 'A', Text, wcslen(Text) > 12 ? "..." : "", AsType ? "type" : "name", \
             TextToo ? " beside a string" : "", PlaceNames[Place]
    ok(Result == Expected, WHERE "result %p, expected %p\n", WHAT, (void *)Result, (void *)Expected);
    ok(Error == ExpectedError, WHERE "error %lu, expected %lu\n", WHAT, Error, ExpectedError);
    ok(!memcmp(Given, &Copy, Size), WHERE "the text has changed\n", WHAT);

    if (Place == OnHeap)
        ok(HeapFree(GetProcessHeap(), 0, Given), WHERE "HeapFree failed, error %lu\n", WHAT, GetLastError());
    else if (Place == ReadOnly)
        ok(VirtualFree(Given, 0, MEM_RELEASE), WHERE "VirtualFree failed, error %lu\n", WHAT, GetLastError());
}

START_TEST(FindResourceNumberName)
{
    ULONG_PTR Result;
    DWORD Error;
    int n, Place, Wide, Which;

    LongDigits[0] = L'#';
    for (n = 1; n <= LONG_DIGITS; n++)
        LongDigits[n] = L'9';

    /* the resource that exists, by both IDs and by both texts */
    for (Which = 0; Which < CallCount; Which++)
    {
        for (Wide = 0; Wide <= 1; Wide++)
        {
            Result = Call(Which, Wide, STRING_TABLE, ID(1), &Error);
            ok(Result != 0, "%s%c by ID failed, error %lu\n", CallNames[Which], Wide ? 'W' : 'A', Error);
            ok(Result == Call(Which, Wide, Wide ? (void *)L"#6" : (void *)"#6", Wide ? (void *)L"#1" : (void *)"#1", &Error),
               "%s%c by number text gave another result than by ID, error %lu\n", CallNames[Which], Wide ? 'W' : 'A', Error);
        }
    }

    for (n = 0; n < RTL_NUMBER_OF(Names); n++)
    {
        for (Place = 0; Place < PlaceCount; Place++)
        {
            for (Wide = 0; Wide <= 1; Wide++)
            {
                for (Which = 0; Which < CallCount; Which++)
                {
                    TestText(Names[n].Text, Names[n].Id, Place, Wide, Which, TRUE, FALSE);
                    if (Which == EnumNames)
                        continue;
                    TestText(Names[n].Text, Names[n].Id, Place, Wide, Which, FALSE, FALSE);
                    TestText(Names[n].Text, Names[n].Id, Place, Wide, Which, TRUE, TRUE);
                    TestText(Names[n].Text, Names[n].Id, Place, Wide, Which, FALSE, TRUE);
                }
            }
        }
    }
}
