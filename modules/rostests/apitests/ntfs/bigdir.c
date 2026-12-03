/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test of listing a directory of tens of thousands of long names: every listing returns every name
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@e2b.dev>
 */

#include "precomp.h"

#define BIG_FILES   60000
#define BIG_NAMELEN 105

static VOID BigName(PWSTR Out, ULONG Index)
{
    ULONG Len;

    Len = (ULONG)_snwprintf(Out, BIG_NAMELEN, L"f%06lu_", Index);
    while (Len < BIG_NAMELEN)
        Out[Len++] = L'x';
    Out[BIG_NAMELEN] = UNICODE_NULL;
}

/* Number of entries of "Dir\Pattern" (the "." and ".." of the directory included), or -1 with the error in *Error. */
static LONG BigCount(PCWSTR Dir, PCWSTR Pattern, PULONG Error)
{
    WCHAR Spec[MAX_PATH];
    WIN32_FIND_DATAW Find;
    HANDLE Search;
    LONG Count = 0;

    _snwprintf(Spec, MAX_PATH - 1, L"%ls\\%ls", Dir, Pattern);
    Spec[MAX_PATH - 1] = UNICODE_NULL;
    Search = FindFirstFileW(Spec, &Find);
    if (Search == INVALID_HANDLE_VALUE)
    {
        *Error = GetLastError();
        return -1;
    }
    do
    {
        Count++;
    } while (FindNextFileW(Search, &Find));
    *Error = GetLastError();
    FindClose(Search);
    return *Error == ERROR_NO_MORE_FILES ? Count : -1;
}

/*
 * A listing took the inode of every entry whose state the file system did not have and kept all of them (nonpaged pool,
 * about 2.7 KB each) until the end of the query, and it collected the entries in buffers as large as the directory: on a
 * 32-bit system a directory of 50,000 names ran the nonpaged pool out, and the next listings failed with
 * ERROR_NO_SYSTEM_RESOURCES.  A directory of 60,000 names of 105 characters is created (a minute on a checked 32-bit build,
 * 15 to 25 seconds on a release build) and listed four times: every listing must return every name.
 */
START_TEST(NtfsBigDirectory)
{
    WCHAR Dir[MAX_PATH], Path[MAX_PATH], Name[BIG_NAMELEN + 1];
    HANDLE File;
    ULONG i, Error, Pass;
    LONG Count;
    DWORD Tick;

    if (!NtInit("NtfsBigDirectory"))
        return;
    NtPath(Dir, L"big");
    ok(CreateDirectoryW(Dir, NULL), "CreateDirectory: %lu\n", GetLastError());

    Tick = GetTickCount();
    for (i = 0; i < BIG_FILES; i++)
    {
        BigName(Name, i);
        _snwprintf(Path, MAX_PATH - 1, L"%ls\\%ls", Dir, Name);
        Path[MAX_PATH - 1] = UNICODE_NULL;
        File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (File == INVALID_HANDLE_VALUE)
        {
            skip("Creating file %lu: error %lu\n", i, GetLastError());
            NtCleanup();
            return;
        }
        CloseHandle(File);
    }
    trace("%d files created in %lu ms\n", BIG_FILES, GetTickCount() - Tick);

    for (Pass = 0; Pass < 4; Pass++)
    {
        Tick = GetTickCount();
        Count = BigCount(Dir, Pass == 3 ? L"f00000*" : L"*", &Error);
        if (Pass == 3)
            ok(Count == 10, "Pass %lu: %ld entries match f00000*, error %lu (expected 10)\n", Pass, Count, Error);
        else
            ok(Count == BIG_FILES + 2, "Pass %lu: %ld entries listed, error %lu (expected %d)\n",
               Pass, Count, Error, BIG_FILES + 2);
        trace("Pass %lu took %lu ms\n", Pass, GetTickCount() - Tick);
    }

    /* an exact name of the middle and of the end of the directory */
    for (i = BIG_FILES / 2; i < BIG_FILES; i += BIG_FILES / 2 - 1)
    {
        BigName(Name, i);
        _snwprintf(Path, MAX_PATH - 1, L"%ls\\%ls", Dir, Name);
        Path[MAX_PATH - 1] = UNICODE_NULL;
        File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        ok(File != INVALID_HANDLE_VALUE, "Opening name %lu: error %lu\n", i, GetLastError());
        if (File != INVALID_HANDLE_VALUE)
            CloseHandle(File);
    }
    Tick = GetTickCount();
    NtCleanup();
    trace("Removing the directory took %lu ms\n", GetTickCount() - Tick);
}
