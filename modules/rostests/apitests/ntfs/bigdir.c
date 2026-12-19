/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test of listing a directory of tens of thousands of long names: every listing returns every name
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <winioctl.h>
#include <reactos/ntfsng_check.h>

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
 * The driver's consistency check (FSCTL_NG_CHECK without repair) of the test volume must not find a directory whose index
 * bitmap is initialized short of its size: Windows' chkdsk reports such a directory as an error in its index.  The bitmap of a
 * directory this large is non-resident.  Skipped where the volume is not an NTFS-NG volume.
 */
static VOID BigCheckIndexBitmaps(VOID)
{
    WCHAR V[8];
    UCHAR Buffer[sizeof(NG_CHECK_RESULT)];
    NG_CHECK_REQUEST Request;
    PNG_CHECK_RESULT Result = (PNG_CHECK_RESULT)Buffer;
    HANDLE Vol;
    DWORD Bytes;

    _snwprintf(V, RTL_NUMBER_OF(V), L"\\\\.\\%c:", NtTestDir()[0]);
    Vol = CreateFileW(V, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (Vol == INVALID_HANDLE_VALUE)
    {
        skip("Opening %ls failed: %lu\n", V, GetLastError());
        return;
    }
    ZeroMemory(Buffer, sizeof(Buffer));
    Request.Version = NG_CHECK_VERSION;
    Request.Flags = 0;
    CopyMemory(Buffer, &Request, sizeof(Request));
    if (!DeviceIoControl(Vol, FSCTL_NG_CHECK, Buffer, sizeof(Buffer), Buffer, sizeof(Buffer), &Bytes, NULL))
        skip("The consistency check of %ls is not available: %lu\n", V, GetLastError());
    else
        ok(!(Result->Flags & NG_CHK_IBMP_INIT), "The check of %ls found an index bitmap initialized short (flags 0x%lx)\n",
           V, Result->Flags);
    CloseHandle(Vol);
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
    BigCheckIndexBitmaps();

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

#define STAT_FILES 40000

/* What the stat test gives file @Index: a size (every 97th file) and the hidden attribute (every 101st). */
static ULONG StatSize(ULONG Index)
{
    return Index % 97 ? 0 : Index % 13 + 1;
}

static BOOLEAN StatHidden(ULONG Index)
{
    return !(Index % 101);
}

/*
 * A listing takes the size, times and attributes of an entry from the inode when the file system still has it, and
 * otherwise from a compact cache of the files whose inodes it gave back (more files than its inode cache keeps).
 * 40,000 empty files (more than the inode cache keeps on any machine) are created; then every 97th gets a size and
 * every 101st the hidden attribute, which takes inodes that were given back and gives them back again changed.  Three
 * listings must each return every entry with its own size and attributes: a stale entry of the compact cache would
 * show a size of 0 or a file without the hidden attribute.
 */
START_TEST(NtfsBigDirectoryStat)
{
    WCHAR Dir[MAX_PATH], Path[MAX_PATH], Spec[MAX_PATH];
    WIN32_FIND_DATAW Find;
    HANDLE File, Search;
    ULONG i, Pass, Seen, Wrong, Index, Written;
    DWORD Tick;
    BYTE Data[16];

    if (!NtInit("NtfsBigDirectoryStat"))
        return;
    NtPath(Dir, L"stat");
    ok(CreateDirectoryW(Dir, NULL), "CreateDirectory: %lu\n", GetLastError());
    Tick = GetTickCount();
    for (i = 0; i < STAT_FILES; i++)
    {
        _snwprintf(Path, MAX_PATH - 1, L"%ls\\stat_%06lu.txt", Dir, i);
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
    trace("%d files created in %lu ms\n", STAT_FILES, GetTickCount() - Tick);

    FillMemory(Data, sizeof(Data), 'x');
    for (i = 0; i < STAT_FILES; i++)
    {
        _snwprintf(Path, MAX_PATH - 1, L"%ls\\stat_%06lu.txt", Dir, i);
        Path[MAX_PATH - 1] = UNICODE_NULL;
        if (StatSize(i))
        {
            File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
            ok(File != INVALID_HANDLE_VALUE, "Opening file %lu: error %lu\n", i, GetLastError());
            if (File == INVALID_HANDLE_VALUE)
                continue;
            Written = 0;
            ok(WriteFile(File, Data, StatSize(i), &Written, NULL) && Written == StatSize(i),
               "Writing file %lu: error %lu\n", i, GetLastError());
            CloseHandle(File);
        }
        if (StatHidden(i))
            ok(SetFileAttributesW(Path, FILE_ATTRIBUTE_HIDDEN), "Hiding file %lu: error %lu\n", i, GetLastError());
    }

    _snwprintf(Spec, MAX_PATH - 1, L"%ls\\*", Dir);
    Spec[MAX_PATH - 1] = UNICODE_NULL;
    for (Pass = 0; Pass < 3; Pass++)
    {
        Seen = Wrong = 0;
        Tick = GetTickCount();
        Search = FindFirstFileW(Spec, &Find);
        ok(Search != INVALID_HANDLE_VALUE, "Pass %lu: FindFirstFile: error %lu\n", Pass, GetLastError());
        if (Search == INVALID_HANDLE_VALUE)
            break;
        do
        {
            if (swscanf(Find.cFileName, L"stat_%06lu.txt", &Index) != 1 || Index >= STAT_FILES)
                continue;
            Seen++;
            if (Find.nFileSizeHigh || Find.nFileSizeLow != StatSize(Index) ||
                !(Find.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) != !StatHidden(Index))
            {
                if (Wrong++ < 5)
                    ok(0, "Pass %lu: %ls has size %lu, attributes 0x%lx (expected %lu, %s)\n", Pass, Find.cFileName,
                       Find.nFileSizeLow, Find.dwFileAttributes, StatSize(Index), StatHidden(Index) ? "hidden" : "not hidden");
            }
        } while (FindNextFileW(Search, &Find));
        ok(GetLastError() == ERROR_NO_MORE_FILES, "Pass %lu: FindNextFile ended with error %lu\n", Pass, GetLastError());
        FindClose(Search);
        ok(Seen == STAT_FILES, "Pass %lu: %lu of %d files listed\n", Pass, Seen, STAT_FILES);
        ok(Wrong == 0, "Pass %lu: %lu entries with a wrong size or attributes\n", Pass, Wrong);
        trace("Pass %lu took %lu ms\n", Pass, GetTickCount() - Tick);
    }

    Tick = GetTickCount();
    NtCleanup();
    trace("Removing the directory took %lu ms\n", GetTickCount() - Tick);
}

#define SEARCH_FILES 80000

/* Searches for "Dir\Name" (no wildcard): TRUE and the entry when one is found; FALSE with the error otherwise. */
static BOOLEAN SearchOne(PCWSTR Dir, PCWSTR Name, WIN32_FIND_DATAW *Find, PULONG Error)
{
    WCHAR Spec[MAX_PATH];
    HANDLE Search;

    _snwprintf(Spec, MAX_PATH - 1, L"%ls\\%ls", Dir, Name);
    Spec[MAX_PATH - 1] = UNICODE_NULL;
    Search = FindFirstFileW(Spec, Find);
    if (Search == INVALID_HANDLE_VALUE)
    {
        *Error = GetLastError();
        return FALSE;
    }
    /* one name, one entry */
    ok(!FindNextFileW(Search, Find) && GetLastError() == ERROR_NO_MORE_FILES,
       "%ls: a second entry, or error %lu\n", Name, GetLastError());
    FindClose(Search);
    *Error = 0;
    return TRUE;
}

/*
 * A search for one name without wildcards (FindFirstFile of a path: cmd's `if exist` and `del`, a program's stat) took a
 * snapshot of the whole directory before it matched the name: a cost that grows with the directory and, once its index
 * and its files' records no longer fit the caches (between 60,000 and 80,000 long names), 1 to 3 s per search.  It is a
 * lookup now.  First what such a search returns (the name as stored, also when asked by another case or by the 8.3 name;
 * a directory; nothing for an absent name), then 40 searches in a directory of 80,000 names, which took 40 s or more and
 * must take a few hundred milliseconds at most.
 */
START_TEST(NtfsBigDirectorySearch)
{
    WCHAR Dir[MAX_PATH], Path[MAX_PATH], Name[64], Short[14];
    WIN32_FIND_DATAW Find;
    HANDLE File;
    ULONG i, Error, Found, Missed;
    DWORD Tick, Took;

    if (!NtInit("NtfsBigDirectorySearch"))
        return;

    /* what one search returns */
    NtPath(Dir, L"small");
    ok(CreateDirectoryW(Dir, NULL), "CreateDirectory: %lu\n", GetLastError());
    _snwprintf(Path, MAX_PATH - 1, L"%ls\\A Long File Name.txt", Dir);
    File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(File != INVALID_HANDLE_VALUE, "CreateFile: %lu\n", GetLastError());
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
    _snwprintf(Path, MAX_PATH - 1, L"%ls\\Sub Directory", Dir);
    ok(CreateDirectoryW(Path, NULL), "CreateDirectory: %lu\n", GetLastError());

    ok(SearchOne(Dir, L"A Long File Name.txt", &Find, &Error), "exact name: error %lu\n", Error);
    ok(!wcscmp(Find.cFileName, L"A Long File Name.txt"), "exact name: found %ls\n", Find.cFileName);
    Short[0] = UNICODE_NULL;
    wcsncpy(Short, Find.cAlternateFileName, 13);
    Short[13] = UNICODE_NULL;
    ok(SearchOne(Dir, L"a long FILE name.TXT", &Find, &Error), "other case: error %lu\n", Error);
    ok(!wcscmp(Find.cFileName, L"A Long File Name.txt"), "other case: found %ls\n", Find.cFileName);
    if (Short[0])
    {
        ok(SearchOne(Dir, Short, &Find, &Error), "8.3 name %ls: error %lu\n", Short, Error);
        ok(!wcscmp(Find.cFileName, L"A Long File Name.txt"), "8.3 name %ls: found %ls\n", Short, Find.cFileName);
        ok(!wcscmp(Find.cAlternateFileName, Short), "8.3 name %ls: alternate %ls\n", Short, Find.cAlternateFileName);
    }
    else
    {
        skip("No 8.3 name on this volume\n");
    }
    ok(SearchOne(Dir, L"sub directory", &Find, &Error), "directory: error %lu\n", Error);
    ok(!wcscmp(Find.cFileName, L"Sub Directory") && (Find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY),
       "directory: found %ls attributes %lx\n", Find.cFileName, Find.dwFileAttributes);
    ok(!SearchOne(Dir, L"absent.txt", &Find, &Error) && Error == ERROR_FILE_NOT_FOUND, "absent name: error %lu\n", Error);

    /* the cost in a big directory */
    NtPath(Dir, L"big");
    ok(CreateDirectoryW(Dir, NULL), "CreateDirectory: %lu\n", GetLastError());
    Tick = GetTickCount();
    for (i = 0; i < SEARCH_FILES; i++)
    {
        _snwprintf(Path, MAX_PATH - 1, L"%ls\\long_file_name_for_the_index_test_%lu.txt", Dir, i);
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
    trace("%d files created in %lu ms\n", SEARCH_FILES, GetTickCount() - Tick);

    Found = Missed = 0;
    Tick = GetTickCount();
    for (i = 0; i < 20; i++)
    {
        _snwprintf(Name, RTL_NUMBER_OF(Name) - 1, L"long_file_name_for_the_index_test_%lu.txt", 1000 + i * 3989);
        Name[RTL_NUMBER_OF(Name) - 1] = UNICODE_NULL;
        if (SearchOne(Dir, Name, &Find, &Error) && !wcscmp(Find.cFileName, Name))
            Found++;
        _snwprintf(Name, RTL_NUMBER_OF(Name) - 1, L"no_such_name_%lu.txt", i);
        Name[RTL_NUMBER_OF(Name) - 1] = UNICODE_NULL;
        if (!SearchOne(Dir, Name, &Find, &Error) && Error == ERROR_FILE_NOT_FOUND)
            Missed++;
    }
    Took = GetTickCount() - Tick;
    ok(Found == 20, "%lu of 20 present names found\n", Found);
    ok(Missed == 20, "%lu of 20 absent names not found\n", Missed);
    ok(Took < 5000, "40 searches in a directory of %d names took %lu ms (expected well under 5 s)\n", SEARCH_FILES, Took);
    trace("40 searches took %lu ms\n", Took);

    Tick = GetTickCount();
    NtCleanup();
    trace("Removing the directories took %lu ms\n", GetTickCount() - Tick);
}
