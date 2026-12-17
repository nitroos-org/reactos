/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Console aliases: add, get, list and delete with ANSI and Unicode strings
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

START_TEST(ConsoleAliases)
{
    static const WCHAR ExeW[] = L"aliastest.exe";
    static const CHAR ExeA[] = "aliastest.exe";
    WCHAR BufW[128];
    CHAR BufA[128];
    DWORD Ret, Len;
    BOOL Ok;

    /* Unicode: add, get */
    Ok = AddConsoleAliasW((LPWSTR)L"ls", (LPWSTR)L"dir", (LPWSTR)ExeW);
    if (!Ok)
    {
        skip("AddConsoleAliasW failed with %lu\n", GetLastError());
        return;
    }
    ZeroMemory(BufW, sizeof(BufW));
    Ret = GetConsoleAliasW((LPWSTR)L"ls", BufW, sizeof(BufW), (LPWSTR)ExeW);
    ok(Ret != 0, "GetConsoleAliasW failed: %lu\n", GetLastError());
    ok(!wcscmp(BufW, L"dir"), "GetConsoleAliasW returned '%ls'\n", BufW);

    /* ANSI: add, get */
    Ok = AddConsoleAliasA((LPSTR)"ll", (LPSTR)"dir /w", (LPSTR)ExeA);
    ok(Ok, "AddConsoleAliasA failed: %lu\n", GetLastError());
    ZeroMemory(BufA, sizeof(BufA));
    Ret = GetConsoleAliasA((LPSTR)"ll", BufA, sizeof(BufA), (LPSTR)ExeA);
    ok(Ret != 0, "GetConsoleAliasA failed: %lu\n", GetLastError());
    ok(!strcmp(BufA, "dir /w"), "GetConsoleAliasA returned '%s'\n", BufA);

    /* The same alias can be read in the other character set */
    ZeroMemory(BufW, sizeof(BufW));
    Ret = GetConsoleAliasW((LPWSTR)L"ll", BufW, sizeof(BufW), (LPWSTR)ExeW);
    ok(Ret != 0 && !wcscmp(BufW, L"dir /w"), "GetConsoleAliasW(ll) returned %lu '%ls'\n", Ret, BufW);

    /* The list holds both, in Unicode */
    Len = GetConsoleAliasesLengthW((LPWSTR)ExeW);
    ok(Len != 0, "GetConsoleAliasesLengthW returned 0: %lu\n", GetLastError());
    if (Len != 0 && Len <= sizeof(BufW))
    {
        ZeroMemory(BufW, sizeof(BufW));
        Ret = GetConsoleAliasesW(BufW, sizeof(BufW), (LPWSTR)ExeW);
        ok(Ret != 0, "GetConsoleAliasesW failed: %lu\n", GetLastError());
        {
            /* The list is a series of "name=target" strings, each ended by a 0 */
            PCWSTR Cur;
            BOOL FoundLs = FALSE, FoundLl = FALSE;

            for (Cur = BufW; *Cur; Cur += wcslen(Cur) + 1)
            {
                if (!wcscmp(Cur, L"ls=dir")) FoundLs = TRUE;
                if (!wcscmp(Cur, L"ll=dir /w")) FoundLl = TRUE;
            }
            ok(FoundLs && FoundLl, "the alias list does not hold both aliases (ls %d, ll %d)\n", FoundLs, FoundLl);
        }
    }

    /* The executable is listed */
    Len = GetConsoleAliasExesLengthW();
    ok(Len != 0, "GetConsoleAliasExesLengthW returned 0\n");

    /* A target of NULL deletes an alias */
    ok(AddConsoleAliasW((LPWSTR)L"ls", NULL, (LPWSTR)ExeW), "deleting 'ls' failed: %lu\n", GetLastError());
    SetLastError(0xDEADBEEF);
    Ret = GetConsoleAliasW((LPWSTR)L"ls", BufW, sizeof(BufW), (LPWSTR)ExeW);
    ok(Ret == 0, "the deleted alias 'ls' is still there\n");
    AddConsoleAliasA((LPSTR)"ll", NULL, (LPSTR)ExeA);
    Ret = GetConsoleAliasA((LPSTR)"ll", BufA, sizeof(BufA), (LPSTR)ExeA);
    ok(Ret == 0, "the deleted alias 'll' is still there\n");
}
