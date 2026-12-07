/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test the name GetTempFileNameW makes from a number the caller gives
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * With a uUnique whose low 16 bits are not 0 GetTempFileNameW creates no file, returns the low 16 bits and the name made
 * of the directory, the prefix (at most three characters), those bits in hex and ".tmp". With low 16 bits that are 0
 * (0x10000, 0x20000) it generates a number and makes the file, as for 0 (Windows Server 2022, measured).
 * The buffer is MAX_PATH characters and the function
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

    if ((Unique & 0xFFFF) == 0)
    {
        /*
         * Windows Server 2022 (measured, 64-bit and 32-bit callers): a number whose low 16 bits are 0 is
         * treated like 0. A number is generated, the file is created, and the return value is that number
         * (not the caller's).
         */
        ok(Ret != Unique, "uUnique 0x%X: the caller's number was returned\n", Unique);
        _snwprintf(Expected, _countof(Expected), L"%ls\\gtu%X.tmp", Dir, Ret);
        Expected[MAX_PATH - 1] = UNICODE_NULL;
        ok(!_wcsicmp(Name, Expected), "uUnique 0x%X: got '%ls', expected '%ls'\n", Unique, Name, Expected);
        ok(GetFileAttributesW(Name) != INVALID_FILE_ATTRIBUTES, "uUnique 0x%X: '%ls' was not created\n", Unique, Name);
        DeleteFileW(Name);
        return;
    }

    /* The return value is the low 16 bits too (Windows Server 2022, measured) */
    ok(Ret == (Unique & 0xFFFF), "uUnique 0x%X: returned 0x%X, expected 0x%X\n", Unique, Ret, Unique & 0xFFFF);
    _snwprintf(Expected, _countof(Expected), L"%ls\\gtu%X.tmp", Dir, Unique & 0xFFFF);
    Expected[MAX_PATH - 1] = UNICODE_NULL;
    ok(!_wcsicmp(Name, Expected), "uUnique 0x%X: got '%ls', expected '%ls'\n", Unique, Name, Expected);
    ok(GetFileAttributesW(Name) == INVALID_FILE_ATTRIBUTES, "uUnique 0x%X: '%ls' was created\n", Unique, Name);
}

START_TEST(GetTempFileNameUnique)
{
    static const UINT Numbers[] = { 0x1234, 0x10000, 0xABCDE, 0x12345, 0x7FFFFFFF, 0xFFFFFFFF, 0xFFFF, 0x1,
                                    0x20000, 0x8000000F, 0xFFFE };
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
