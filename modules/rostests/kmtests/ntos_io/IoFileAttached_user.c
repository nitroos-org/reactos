/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IoFileAttached test, user-mode part: a driver opens a file object by pointer while attached
 *              to the system process
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * On every fixed NTFS and FAT volume a file is created in the root and opened twice (synchronous and
 * overlapped). For each handle the driver references the file object, attaches to the system process and
 * opens the object by pointer (KernelMode and UserMode, no access and FILE_READ_DATA | READ_CONTROL, a kernel
 * handle or a handle of the system process, inside and outside a critical region), queries the file and reads
 * its first bytes through the new handle, closes it and detaches. Every row must come back; a KernelMode open
 * must give a working handle. What the access check of a UserMode open grants is only traced.
 */

#include <kmt_test.h>
#include "IoFileAttached.h"

#define FILE_SIZE 1234

static
VOID
RunHandle(
    _In_ PCWSTR Volume,
    _In_ PCWSTR Kind,
    _In_ HANDLE hFile)
{
    static const ULONG FlagSets[] =
    {
        IOFA_NO_ATTACH | IOFA_READ,
        0,
        IOFA_READ,
        IOFA_PROCESS_HANDLE | IOFA_READ,
        IOFA_CRITICAL_REGION,
        IOFA_CRITICAL_REGION | IOFA_READ,
        IOFA_CRITICAL_REGION | IOFA_PROCESS_HANDLE | IOFA_READ,
        IOFA_USER_MODE,
        IOFA_USER_MODE | IOFA_READ,
        IOFA_USER_MODE | IOFA_PROCESS_HANDLE | IOFA_READ,
        IOFA_USER_MODE | IOFA_CRITICAL_REGION | IOFA_READ,
    };
    static const ACCESS_MASK Accesses[] = { 0, FILE_READ_DATA | READ_CONTROL };
    union
    {
        IOFA_REQUEST Request;
        IOFA_RESULT Result;
    } Buffer;
    DWORD Error, Length;
    ULONG i, j;

    for (i = 0; i < RTL_NUMBER_OF(FlagSets); i++)
    {
        for (j = 0; j < RTL_NUMBER_OF(Accesses); j++)
        {
            RtlZeroMemory(&Buffer, sizeof(Buffer));
            Buffer.Request.FileHandle = (ULONG_PTR)hFile;
            Buffer.Request.Flags = FlagSets[i];
            Buffer.Request.DesiredAccess = Accesses[j];
            Length = sizeof(Buffer.Result);
            Error = KmtSendBufferToDriver(IOCTL_IOFILEATTACHED_OPEN, &Buffer, sizeof(Buffer.Request), &Length);
            ok(Error == ERROR_SUCCESS, "%ls %ls flags 0x%lx access 0x%lx: error %lu\n",
               Volume, Kind, FlagSets[i], Accesses[j], Error);
            if (Error != ERROR_SUCCESS)
                continue;
            if (FlagSets[i] & IOFA_USER_MODE)
            {
                /* the access check of a user-mode open: what it grants is not asserted here, only that the
                   driver comes back from it */
                trace("%ls %ls flags 0x%lx access 0x%lx: open 0x%lx query 0x%lx read 0x%lx\n",
                      Volume, Kind, FlagSets[i], Accesses[j], Buffer.Result.OpenStatus,
                      Buffer.Result.QueryStatus, Buffer.Result.ReadStatus);
                continue;
            }
            ok(Buffer.Result.OpenStatus == STATUS_SUCCESS, "%ls %ls flags 0x%lx access 0x%lx: open 0x%lx\n",
               Volume, Kind, FlagSets[i], Accesses[j], Buffer.Result.OpenStatus);
            if (Buffer.Result.OpenStatus != STATUS_SUCCESS)
                continue;
            if (FlagSets[i] & IOFA_READ)
            {
                ok(Buffer.Result.ReadStatus == STATUS_SUCCESS, "%ls %ls flags 0x%lx access 0x%lx: read 0x%lx\n",
                   Volume, Kind, FlagSets[i], Accesses[j], Buffer.Result.ReadStatus);
                ok(Buffer.Result.FirstByte == 0x5a, "%ls %ls flags 0x%lx access 0x%lx: first byte 0x%lx\n",
                   Volume, Kind, FlagSets[i], Accesses[j], Buffer.Result.FirstByte);
            }
            ok(Buffer.Result.QueryStatus == STATUS_SUCCESS, "%ls %ls flags 0x%lx access 0x%lx: query 0x%lx\n",
               Volume, Kind, FlagSets[i], Accesses[j], Buffer.Result.QueryStatus);
            ok(Buffer.Result.EndOfFile == FILE_SIZE, "%ls %ls flags 0x%lx access 0x%lx: size %I64u\n",
               Volume, Kind, FlagSets[i], Accesses[j], Buffer.Result.EndOfFile);
            ok(Buffer.Result.CloseStatus == STATUS_SUCCESS, "%ls %ls flags 0x%lx access 0x%lx: close 0x%lx\n",
               Volume, Kind, FlagSets[i], Accesses[j], Buffer.Result.CloseStatus);
        }
    }
}

static
BOOLEAN
RunVolume(
    _In_ PCWSTR Volume)
{
    WCHAR FsName[32], Path[MAX_PATH];
    BYTE Data[FILE_SIZE];
    HANDLE hFile;
    DWORD Written;

    if (GetDriveTypeW(Volume) != DRIVE_FIXED)
        return FALSE;
    if (!GetVolumeInformationW(Volume, NULL, 0, NULL, NULL, NULL, FsName, RTL_NUMBER_OF(FsName)))
        return FALSE;
    if (wcscmp(FsName, L"NTFS") && wcsncmp(FsName, L"FAT", 3))
    {
        trace("%ls: %ls, not tested\n", Volume, FsName);
        return FALSE;
    }
    trace("%ls: %ls\n", Volume, FsName);

    StringCbPrintfW(Path, sizeof(Path), L"%lskmtest_iofileattached.tmp", Volume);
    hFile = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "CreateFile(%ls) failed with %lu\n", Path, GetLastError());
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    memset(Data, 0x5a, sizeof(Data));
    ok(WriteFile(hFile, Data, sizeof(Data), &Written, NULL), "WriteFile failed with %lu\n", GetLastError());
    CloseHandle(hFile);

    hFile = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "CreateFile(%ls) failed with %lu\n", Path, GetLastError());
    if (hFile != INVALID_HANDLE_VALUE)
    {
        RunHandle(Volume, L"synchronous", hFile);
        CloseHandle(hFile);
    }

    hFile = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "CreateFile(%ls, overlapped) failed with %lu\n", Path, GetLastError());
    if (hFile != INVALID_HANDLE_VALUE)
    {
        RunHandle(Volume, L"overlapped", hFile);
        CloseHandle(hFile);
    }

    ok(DeleteFileW(Path), "DeleteFile(%ls) failed with %lu\n", Path, GetLastError());
    return TRUE;
}

START_TEST(IoFileAttached)
{
    WCHAR Volume[4] = L"A:\\";
    DWORD Drives, Error;
    ULONG Tested = 0;
    INT i;

    Error = KmtLoadAndOpenDriver(L"IoFileAttached", TRUE);
    ok_eq_int(Error, ERROR_SUCCESS);
    if (Error)
        return;

    Drives = GetLogicalDrives();
    for (i = 2; i < 26; i++)
    {
        if (!(Drives & (1 << i)))
            continue;
        Volume[0] = (WCHAR)(L'A' + i);
        if (RunVolume(Volume))
            Tested++;
    }
    ok(Tested > 0, "no NTFS or FAT volume was tested\n");

    KmtCloseDriver();
    KmtUnloadDriver();
}
