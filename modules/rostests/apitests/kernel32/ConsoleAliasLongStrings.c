/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Console alias calls with strings of tens of thousands of characters
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* The strings travel to the console in a capture buffer that has to fit the memory shared with csrss */
static
VOID
Test_LongTargetW(VOID)
{
    static const WCHAR Exe[] = L"aliaslong.exe";
    PWCHAR Target;
    DWORD Length, i;
    BOOL Ok;

    Target = HeapAlloc(GetProcessHeap(), 0, 32768 * sizeof(WCHAR));
    if (!Target)
    {
        skip("no memory\n");
        goto Done;
    }
    for (i = 0; i < 32767; i++)
        Target[i] = L'a';
    Target[32767] = 0;

    SetLastError(0xDEADBEEF);
    Ok = AddConsoleAliasW((LPWSTR)L"x", Target, (LPWSTR)Exe);
    ok(Ok, "AddConsoleAliasW with 32767 characters failed with %lu\n", GetLastError());
    if (!Ok)
        goto Done;

    Length = GetConsoleAliasesLengthW((LPWSTR)Exe);
    ok(Length == 65540, "GetConsoleAliasesLengthW returned %lu\n", Length);

    AddConsoleAliasW((LPWSTR)L"x", NULL, (LPWSTR)Exe);
Done:
    if (Target)
        HeapFree(GetProcessHeap(), 0, Target);
}

static
VOID
Test_LongTargetA(VOID)
{
    static const CHAR Exe[] = "aliaslong.exe";
    PCHAR Target;
    BOOL Ok;

    Target = HeapAlloc(GetProcessHeap(), 0, 60001);
    if (!Target)
    {
        skip("no memory\n");
        goto Done;
    }
    memset(Target, 'a', 60000);
    Target[60000] = 0;

    SetLastError(0xDEADBEEF);
    Ok = AddConsoleAliasA((LPSTR)"x", Target, (LPSTR)Exe);
    ok(Ok, "AddConsoleAliasA with 60000 characters failed with %lu\n", GetLastError());
    if (!Ok)
        goto Done;

    AddConsoleAliasA((LPSTR)"x", NULL, (LPSTR)Exe);
Done:
    if (Target)
        HeapFree(GetProcessHeap(), 0, Target);
}

START_TEST(ConsoleAliasLongStrings)
{
    if (!AddConsoleAliasW((LPWSTR)L"probe", (LPWSTR)L"x", (LPWSTR)L"aliaslong.exe"))
    {
        skip("AddConsoleAliasW failed with %lu\n", GetLastError());
        return;
    }
    AddConsoleAliasW((LPWSTR)L"probe", NULL, (LPWSTR)L"aliaslong.exe");

    Test_LongTargetW();
    Test_LongTargetA();
}
