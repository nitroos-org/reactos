/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Console alias calls whose last captured piece is only a few bytes long
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static
VOID
CheckAliasA(LPCSTR Name, LPCSTR Target, LPCSTR Exe, LPCSTR What)
{
    CHAR Buf[16];
    DWORD Ret;
    BOOL Ok;

    SetLastError(0xDEADBEEF);
    Ok = AddConsoleAliasA((LPSTR)Name, (LPSTR)Target, (LPSTR)Exe);
    ok(Ok, "%s: AddConsoleAliasA failed with %lu\n", What, GetLastError());
    if (!Ok)
        return;

    ZeroMemory(Buf, sizeof(Buf));
    Ret = GetConsoleAliasA((LPSTR)Name, Buf, sizeof(Buf), (LPSTR)Exe);
    ok(Ret != 0 && !strcmp(Buf, Target), "%s: GetConsoleAliasA returned %lu '%s'\n", What, Ret, Buf);
    AddConsoleAliasA((LPSTR)Name, NULL, (LPSTR)Exe);
}

static
VOID
CheckAliasW(LPCWSTR Name, LPCWSTR Target, LPCWSTR Exe, LPCSTR What)
{
    WCHAR Buf[16];
    DWORD Ret;
    BOOL Ok;

    SetLastError(0xDEADBEEF);
    Ok = AddConsoleAliasW((LPWSTR)Name, (LPWSTR)Target, (LPWSTR)Exe);
    ok(Ok, "%s: AddConsoleAliasW failed with %lu\n", What, GetLastError());
    if (!Ok)
        return;

    ZeroMemory(Buf, sizeof(Buf));
    Ret = GetConsoleAliasW((LPWSTR)Name, Buf, sizeof(Buf), (LPWSTR)Exe);
    ok(Ret != 0 && !wcscmp(Buf, Target), "%s: GetConsoleAliasW returned %lu '%ls'\n", What, Ret, Buf);
    AddConsoleAliasW((LPWSTR)Name, NULL, (LPWSTR)Exe);
}

static
VOID
Test_ProgramNameLengths(VOID)
{
    static const ULONG Lengths[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 10000, 21845 };
    ULONG i;
    PSTR ExeA;
    PWSTR ExeW;
    CHAR What[64];

    ExeA = HeapAlloc(GetProcessHeap(), 0, 21846);
    ExeW = HeapAlloc(GetProcessHeap(), 0, 21846 * sizeof(WCHAR));
    if (!ExeA || !ExeW)
    {
        skip("no memory\n");
        goto Done;
    }

    for (i = 0; i < ARRAYSIZE(Lengths); i++)
    {
        ULONG j;

        for (j = 0; j < Lengths[i]; j++)
        {
            ExeA[j] = 'e';
            ExeW[j] = L'e';
        }
        ExeA[j] = 0;
        ExeW[j] = 0;

        sprintf(What, "program name of %lu characters, target of one", Lengths[i]);
        CheckAliasA("x", "x", ExeA, What);
        /* 21845 wide characters need most of the shared memory of the process: only the narrow call is asked */
        if (Lengths[i] < 21845)
            CheckAliasW(L"x", L"x", ExeW, What);
    }

Done:
    if (ExeA)
        HeapFree(GetProcessHeap(), 0, ExeA);
    if (ExeW)
        HeapFree(GetProcessHeap(), 0, ExeW);
}

static
VOID
Test_ShortStrings(VOID)
{
    CheckAliasA("x", "y", "a.exe", "x, y, a.exe");
    CheckAliasA("x", "y", "a", "x, y, a");
    CheckAliasA("x", "y", "abcd", "x, y, abcd");
    CheckAliasW(L"x", L"y", L"a.exe", "x, y, a.exe");
    CheckAliasW(L"x", L"y", L"a", "x, y, a");
}

static
VOID
Test_ExesBufferSizes(VOID)
{
    static const CHAR Exe[] = "capturelastpiece.exe";
    PCHAR Buf;
    DWORD Needed, Size, Ret;

    if (!AddConsoleAliasA((LPSTR)"x", (LPSTR)"y", (LPSTR)Exe))
    {
        skip("AddConsoleAliasA failed with %lu\n", GetLastError());
        return;
    }

    Needed = GetConsoleAliasExesLengthA();
    ok(Needed != 0, "GetConsoleAliasExesLengthA returned 0\n");
    Buf = HeapAlloc(GetProcessHeap(), 0, Needed + 256);
    if (Needed == 0 || !Buf)
        goto Done;

    /* A buffer that is too small gets nothing, and the call is not refused as malformed */
    for (Size = 0; Size < Needed; Size++)
    {
        FillMemory(Buf, Needed + 256, 0x5A);
        SetLastError(0xDEADBEEF);
        Ret = GetConsoleAliasExesA(Buf, Size);
        ok(Ret == 0, "buffer of %lu: returned %lu\n", Size, Ret);
        ok(GetLastError() != ERROR_INVALID_PARAMETER, "buffer of %lu: refused as malformed\n", Size);
    }

    FillMemory(Buf, Needed + 256, 0x5A);
    Ret = GetConsoleAliasExesA(Buf, Needed + 256);
    ok(Ret != 0, "buffer of %lu: returned 0 with %lu\n", Needed + 256, GetLastError());

Done:
    if (Buf)
        HeapFree(GetProcessHeap(), 0, Buf);
    AddConsoleAliasA((LPSTR)"x", NULL, (LPSTR)Exe);
}

START_TEST(ConsoleCaptureLastPiece)
{
    if (!AddConsoleAliasW((LPWSTR)L"probe", (LPWSTR)L"x", (LPWSTR)L"capturelastpiece.exe"))
    {
        skip("AddConsoleAliasW failed with %lu\n", GetLastError());
        return;
    }
    AddConsoleAliasW((LPWSTR)L"probe", NULL, (LPWSTR)L"capturelastpiece.exe");

    /* first: the list of programs only grows, and the sizes below are those of a short list */
    Test_ExesBufferSizes();
    Test_ShortStrings();
    Test_ProgramNameLengths();
}
