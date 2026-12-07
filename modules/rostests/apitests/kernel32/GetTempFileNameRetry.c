/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test GetTempFileNameW when the first names it tries cannot be created
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * GetTempFileNameW with uUnique 0 tries one number after the other until it can create the file. Files for the next
 * numbers are created first, so that its first tries fail; the name it returns must still be the directory, the
 * prefix and one number, and nothing may be written past the end of the buffer. Before the fix every failed try
 * appended its number after the previous one (and enough of them ran past the buffer).
 */

#include "precomp.h"

#define TAKEN 32
#define GUARD 64

static
VOID
MakeName(
    _Out_writes_(MAX_PATH) PWSTR Buffer,
    _In_ PCWSTR Dir,
    _In_ UINT Id)
{
    _snwprintf(Buffer, MAX_PATH, L"%ls\\gtr%X.tmp", Dir, Id);
}

START_TEST(GetTempFileNameRetry)
{
    WCHAR TempDir[MAX_PATH], Dir[MAX_PATH], Path[MAX_PATH], Expected[MAX_PATH];
    WCHAR Name[MAX_PATH + GUARD];
    UINT Id, Next, i;
    HANDLE File;
    BOOL GuardOk;

    ok(GetTempPathW(MAX_PATH, TempDir) != 0, "GetTempPathW failed: %lu\n", GetLastError());
    _snwprintf(Dir, MAX_PATH, L"%lsGtfnRetry%lu", TempDir, GetCurrentProcessId());
    CreateDirectoryW(Dir, NULL);

    Id = GetTempFileNameW(Dir, L"gtr", 0, Name);
    ok(Id != 0, "GetTempFileNameW failed: %lu\n", GetLastError());
    if (!Id)
        goto Cleanup;

    /* The next numbers are taken */
    for (i = 1; i <= TAKEN; i++)
    {
        MakeName(Path, Dir, (Id + i) & 0xFFFF);
        File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (File != INVALID_HANDLE_VALUE)
            CloseHandle(File);
    }

    for (i = 0; i < _countof(Name); i++)
        Name[i] = 0xCCCC;
    Next = GetTempFileNameW(Dir, L"gtr", 0, Name);
    ok(Next != 0, "GetTempFileNameW failed: %lu\n", GetLastError());
    for (GuardOk = TRUE, i = MAX_PATH; i < _countof(Name); i++)
        GuardOk = GuardOk && (Name[i] == 0xCCCC);
    ok(GuardOk, "written past the end of the buffer\n");
    if (Next)
    {
        Name[MAX_PATH - 1] = UNICODE_NULL;
        MakeName(Expected, Dir, Next);
        ok(!_wcsicmp(Name, Expected), "got '%ls', expected '%ls'\n", Name, Expected);
        ok(GetFileAttributesW(Expected) != INVALID_FILE_ATTRIBUTES, "'%ls' was not created\n", Expected);
        DeleteFileW(Name);
        DeleteFileW(Expected);
    }

Cleanup:
    MakeName(Path, Dir, Id);
    DeleteFileW(Path);
    for (i = 1; i <= TAKEN; i++)
    {
        MakeName(Path, Dir, (Id + i) & 0xFFFF);
        DeleteFileW(Path);
    }
    ok(RemoveDirectoryW(Dir), "RemoveDirectoryW failed: %lu\n", GetLastError());
}
