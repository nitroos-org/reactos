/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test the name GetTempFileNameW makes from a number the caller gives
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@e2b.dev>
 *
 * With a nonzero uUnique GetTempFileNameW creates no file and returns the name made of the directory, the prefix
 * (at most three characters), the number in hex and ".tmp". The buffer is MAX_PATH characters and the function
 * checks the directory's length for four digits: the name has the low 16 bits of the number. Before the fix a
 * number of five hex digits was not terminated and a larger one was not converted at all, so the name went on with
 * whatever followed on the stack (and could run past the caller's buffer).
 */

#include "precomp.h"

#define GUARD 64

static
VOID
CheckName(
    _In_ PCWSTR Dir,
    _In_ UINT Unique)
{
    WCHAR Name[MAX_PATH + GUARD], Expected[MAX_PATH];
    UINT Ret, i;
    BOOL GuardOk;

    for (i = 0; i < _countof(Name); i++)
        Name[i] = 0xCCCC;

    SetLastError(0xdeadbeef);
    Ret = GetTempFileNameW(Dir, L"gtu", Unique, Name);
    ok(Ret != 0, "uUnique 0x%X: GetTempFileNameW failed: %lu\n", Unique, GetLastError());

    for (GuardOk = TRUE, i = MAX_PATH; i < _countof(Name); i++)
        GuardOk = GuardOk && (Name[i] == 0xCCCC);
    ok(GuardOk, "uUnique 0x%X: written past the end of the buffer\n", Unique);
    if (!Ret)
        return;

    Name[MAX_PATH - 1] = UNICODE_NULL;
    _snwprintf(Expected, _countof(Expected), L"%ls\\gtu%X.tmp", Dir, Unique & 0xFFFF);
    Expected[MAX_PATH - 1] = UNICODE_NULL;
    ok(!_wcsicmp(Name, Expected), "uUnique 0x%X: got '%ls', expected '%ls'\n", Unique, Name, Expected);
    ok(GetFileAttributesW(Name) == INVALID_FILE_ATTRIBUTES, "uUnique 0x%X: '%ls' was created\n", Unique, Name);
}

START_TEST(GetTempFileNameUnique)
{
    static const UINT Numbers[] = { 0x1234, 0x10000, 0xABCDE, 0x12345, 0x7FFFFFFF, 0xFFFFFFFF, 0xFFFF, 0x1 };
    WCHAR TempDir[MAX_PATH], Dir[MAX_PATH], LongDir[MAX_PATH];
    SIZE_T Length;
    UINT i;

    ok(GetTempPathW(MAX_PATH, TempDir) != 0, "GetTempPathW failed: %lu\n", GetLastError());
    _snwprintf(Dir, _countof(Dir), L"%lsGtfnUnique%lu", TempDir, GetCurrentProcessId());
    Dir[MAX_PATH - 1] = UNICODE_NULL;
    ok(CreateDirectoryW(Dir, NULL), "CreateDirectoryW failed: %lu\n", GetLastError());

    for (i = 0; i < _countof(Numbers); i++)
        CheckName(Dir, Numbers[i]);

    /* A directory as long as the function allows: the name ends at the last character of the buffer */
    wcscpy(LongDir, Dir);
    wcscat(LongDir, L"\\");
    Length = wcslen(LongDir);
    while (Length < MAX_PATH - 3 - 4 - 4 - 1 - 1)
        LongDir[Length++] = L'L';
    LongDir[Length] = UNICODE_NULL;
    if (CreateDirectoryW(LongDir, NULL))
    {
        for (i = 0; i < _countof(Numbers); i++)
            CheckName(LongDir, Numbers[i]);
        ok(RemoveDirectoryW(LongDir), "RemoveDirectoryW failed: %lu\n", GetLastError());
    }
    else
    {
        skip("Cannot create the long directory: %lu\n", GetLastError());
    }

    ok(RemoveDirectoryW(Dir), "RemoveDirectoryW failed: %lu\n", GetLastError());
}
