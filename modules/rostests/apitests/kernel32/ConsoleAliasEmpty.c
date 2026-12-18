/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Console aliases with an empty name: the console keeps answering
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

START_TEST(ConsoleAliasEmpty)
{
    static const WCHAR ExeW[] = L"aliasempty.exe";
    static const CHAR ExeA[] = "aliasempty.exe";
    WCHAR BufW[128];
    CHAR BufA[128];
    DWORD Ret;
    BOOL Ok;

    if (!AddConsoleAliasW((LPWSTR)L"probe", (LPWSTR)L"x", (LPWSTR)ExeW))
    {
        skip("AddConsoleAliasW failed with %lu\n", GetLastError());
        return;
    }

    /* Empty names and targets in both character sets: whatever the result, the calls return */
    Ok = AddConsoleAliasA((LPSTR)"", (LPSTR)"dir", (LPSTR)ExeA);
    trace("AddConsoleAliasA(empty source) returned %d (%lu)\n", Ok, GetLastError());
    Ok = AddConsoleAliasW((LPWSTR)L"", (LPWSTR)L"dir", (LPWSTR)ExeW);
    trace("AddConsoleAliasW(empty source) returned %d (%lu)\n", Ok, GetLastError());
    Ok = AddConsoleAliasA((LPSTR)"e", (LPSTR)"", (LPSTR)ExeA);
    trace("AddConsoleAliasA(empty target) returned %d (%lu)\n", Ok, GetLastError());
    Ret = GetConsoleAliasA((LPSTR)"", BufA, sizeof(BufA), (LPSTR)ExeA);
    trace("GetConsoleAliasA(empty source) returned %lu (%lu)\n", Ret, GetLastError());
    Ret = GetConsoleAliasesLengthA((LPSTR)ExeA);
    trace("GetConsoleAliasesLengthA returned %lu\n", Ret);
    ZeroMemory(BufA, sizeof(BufA));
    Ret = GetConsoleAliasesA(BufA, sizeof(BufA), (LPSTR)ExeA);
    trace("GetConsoleAliasesA returned %lu\n", Ret);
    ZeroMemory(BufW, sizeof(BufW));
    Ret = GetConsoleAliasesW(BufW, sizeof(BufW), (LPWSTR)ExeW);
    trace("GetConsoleAliasesW returned %lu\n", Ret);

    /* The console still answers */
    ZeroMemory(BufW, sizeof(BufW));
    Ret = GetConsoleAliasW((LPWSTR)L"probe", BufW, sizeof(BufW), (LPWSTR)ExeW);
    ok(Ret != 0 && !wcscmp(BufW, L"x"), "the console no longer answers: %lu '%ls'\n", Ret, BufW);
    AddConsoleAliasW((LPWSTR)L"probe", NULL, (LPWSTR)ExeW);
}
