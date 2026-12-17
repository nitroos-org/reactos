/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NTFS: on a full volume, a delete followed by the create of a file of another name succeeds
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/*
 * Runs only on a small NTFS volume given for it (NTFS_APITEST_SMALL_VOLUME=X:, at most 128 MB, not the system volume), which
 * it fills completely; what it made is removed again at the end.  The volume should be empty: the rows count on the room
 * being taken by their own files.  Without the variable, a fixed volume labelled NTFSFULLVOL is taken, under the same
 * conditions (a test runner that cannot set a variable attaches such a disk).
 *
 * Measured on Windows 10 (22H2), twice, on a 64 MB volume formatted by Windows (4096-byte clusters), files filling it until
 * the first ERROR_DISK_FULL, then 500 times: delete one, create one of another name in another directory:
 *   100-byte files (resident): 500 of 500 creates succeed.
 *   4096-byte files: 477 of 500 succeed, 23 fail with ERROR_DISK_FULL at the write.
 * Every refusal is ERROR_DISK_FULL.
 */

#define FV_CYCLES 500

static WCHAR FvRoot[MAX_PATH];

/* 0, or the Win32 error of the step that failed (the file is removed then). */
static DWORD FvMake(PCWSTR Path, DWORD Size)
{
    static BYTE Data[4096];
    HANDLE H;
    DWORD Done = 0, Error;

    memset(Data, 'f', sizeof(Data));
    H = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (H == INVALID_HANDLE_VALUE)
        return GetLastError();
    if (!WriteFile(H, Data, Size, &Done, NULL) || Done != Size)
    {
        Error = GetLastError();
        CloseHandle(H);
        DeleteFileW(Path);
        return Error ? Error : ERROR_HANDLE_EOF;
    }
    CloseHandle(H);
    return 0;
}

static VOID FvRemoveDir(PCWSTR Dir)
{
    WCHAR Pattern[MAX_PATH], Path[MAX_PATH];
    WIN32_FIND_DATAW Fd;
    HANDLE Find;

    _snwprintf(Pattern, MAX_PATH - 1, L"%ls\\*", Dir);
    Find = FindFirstFileW(Pattern, &Fd);
    if (Find != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (Fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                continue;
            _snwprintf(Path, MAX_PATH - 1, L"%ls\\%ls", Dir, Fd.cFileName);
            DeleteFileW(Path);
        } while (FindNextFileW(Find, &Fd));
        FindClose(Find);
    }
    RemoveDirectoryW(Dir);
}

/* Fills the volume with files of Size bytes in <root>\q, then FV_CYCLES times deletes one and creates one of another name
   in <root>\r; returns the number of creates refused (each must be ERROR_DISK_FULL). */
static ULONG FvPairs(DWORD Size)
{
    WCHAR Q[MAX_PATH], R[MAX_PATH], Path[MAX_PATH];
    ULONG Filled = 0, i, Refused = 0, Other = 0;
    DWORD Error;

    _snwprintf(Q, MAX_PATH - 1, L"%ls\\q", FvRoot);
    _snwprintf(R, MAX_PATH - 1, L"%ls\\r", FvRoot);
    ok(CreateDirectoryW(Q, NULL), "%lu bytes: creating %ls: %lu\n", Size, Q, GetLastError());
    ok(CreateDirectoryW(R, NULL), "%lu bytes: creating %ls: %lu\n", Size, R, GetLastError());
    for (;;)
    {
        _snwprintf(Path, MAX_PATH - 1, L"%ls\\f%06lu", Q, Filled);
        Error = FvMake(Path, Size);
        if (Error)
            break;
        if (++Filled >= 200000)
            break;
    }
    ok(Error == ERROR_DISK_FULL, "%lu bytes: the fill ended with error %lu after %lu files\n", Size, Error, Filled);
    trace("%lu bytes: %lu files fill the volume\n", Size, Filled);
    for (i = 0; i < FV_CYCLES && i < Filled; i++)
    {
        _snwprintf(Path, MAX_PATH - 1, L"%ls\\f%06lu", Q, i);
        ok(DeleteFileW(Path), "%lu bytes: deleting %ls: %lu\n", Size, Path, GetLastError());
        _snwprintf(Path, MAX_PATH - 1, L"%ls\\g%06lu", R, i);
        Error = FvMake(Path, Size);
        if (Error == ERROR_DISK_FULL)
            Refused++;
        else if (Error)
            Other++;
    }
    ok(Other == 0, "%lu bytes: %lu creates failed with an error other than ERROR_DISK_FULL\n", Size, Other);
    trace("%lu bytes: %lu of %lu creates after a delete refused\n", Size, Refused, i);
    FvRemoveDir(R);
    FvRemoveDir(Q);
    return Refused;
}

/* The first fixed volume labelled NTFSFULLVOL, as "X:" in Volume; FALSE if there is none. */
static BOOL FvFindLabelled(PWSTR Volume)
{
    WCHAR Root[4], Label[MAX_PATH + 1];
    DWORD Drives = GetLogicalDrives();
    int i;

    for (i = 2; i < 26; i++)
    {
        if (!(Drives & (1UL << i)))
            continue;
        Root[0] = (WCHAR)(L'A' + i);
        Root[1] = L':';
        Root[2] = L'\\';
        Root[3] = 0;
        if (GetDriveTypeW(Root) != DRIVE_FIXED ||
            !GetVolumeInformationW(Root, Label, RTL_NUMBER_OF(Label), NULL, NULL, NULL, NULL, 0) ||
            wcscmp(Label, L"NTFSFULLVOL"))
            continue;
        Volume[0] = Root[0];
        Volume[1] = L':';
        Volume[2] = 0;
        return TRUE;
    }
    return FALSE;
}

START_TEST(NtfsFullVolumeReuse)
{
    WCHAR Volume[8], Root[8], System[MAX_PATH], FsName[32];
    ULARGE_INTEGER Free, Total, TotalFree;
    DWORD Len;
    ULONG Refused;

    Len = GetEnvironmentVariableW(L"NTFS_APITEST_SMALL_VOLUME", Volume, RTL_NUMBER_OF(Volume));
    if ((!Len || Len >= RTL_NUMBER_OF(Volume) || Volume[1] != L':') && !FvFindLabelled(Volume))
    {
        skip("NTFS_APITEST_SMALL_VOLUME (a small NTFS volume to fill, X:) is not set and no volume is labelled NTFSFULLVOL\n");
        return;
    }
    _snwprintf(Root, RTL_NUMBER_OF(Root) - 1, L"%lc:\\", Volume[0]);
    Root[RTL_NUMBER_OF(Root) - 1] = 0;
    GetSystemWindowsDirectoryW(System, MAX_PATH);
    if (towupper(System[0]) == towupper(Volume[0]) ||
        !GetVolumeInformationW(Root, NULL, 0, NULL, NULL, NULL, FsName, RTL_NUMBER_OF(FsName)) || wcscmp(FsName, L"NTFS") ||
        !GetDiskFreeSpaceExW(Root, &Free, &Total, &TotalFree) || Total.QuadPart > (128ULL << 20))
    {
        skip("%ls is the system volume, not NTFS or larger than 128 MB\n", Root);
        return;
    }
    _snwprintf(FvRoot, MAX_PATH - 1, L"%lc:\\ntfs_fullvol", Volume[0]);
    ok(CreateDirectoryW(FvRoot, NULL), "Creating %ls: %lu\n", FvRoot, GetLastError());

    /* Windows: 23 of 500 refused; at most a few more */
    Refused = FvPairs(4096);
    ok(Refused <= 30, "4096-byte files: %lu of %u creates after a delete refused\n", Refused, FV_CYCLES);
    /* Windows: none refused */
    Refused = FvPairs(100);
    ok(Refused == 0, "100-byte files: %lu of %u creates after a delete refused\n", Refused, FV_CYCLES);

    RemoveDirectoryW(FvRoot);
}
