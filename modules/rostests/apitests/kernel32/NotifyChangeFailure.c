/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test ReadDirectoryChangesW when the directory's notification state cannot be allocated
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Debug builds of the kernel cannot allocate the notification state of a directory whose name ends in
 * FsRtlDbgFailNotify (FsRtlNotifyFullChangeDirectory raises then, as it does when the paged pool is short). A watch of
 * such a directory must fail, every time; a watch of another directory must report a file created in it. Before the
 * fix the file system let the exception out of its dispatch routine (a kernel stop). Without the hook (Release builds)
 * the first watch pends and the rows are skipped.
 *
 * The rows run on the volume of the temporary directory and then on every other local volume of the system (a second
 * disk with FAT, ext2 or btrfs, a CD): on a writable volume the test creates its own directories at the root, on a
 * volume it cannot write (a CD) it uses a directory named FsRtlDbgFailNotify at the root if there is one.
 */

#include "precomp.h"

#define ROUNDS 10

static
HANDLE
OpenDir(
    _In_ PCWSTR Path)
{
    return CreateFileW(Path, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                       OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, NULL);
}

/*
 * Watches FailDir ROUNDS times (each must fail), then watches OkDir. OkDir is NULL on a volume that is not writable:
 * the root of the volume is watched and must pend. Returns FALSE when the first watch pends (no injection).
 */
static
BOOL
RunRows(
    _In_ PCWSTR Label,
    _In_ PCWSTR FailDir,
    _In_opt_ PCWSTR OkDir,
    _In_ PCWSTR RootDir)
{
    WCHAR File[MAX_PATH];
    DWORD Buffer[256], Done, Error;
    OVERLAPPED Ov;
    HANDLE hDir, hFile;
    ULONG i, Failed = 0;
    BOOL Ret;

    ZeroMemory(&Ov, sizeof(Ov));
    Ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);

    for (i = 0; i < ROUNDS; i++)
    {
        hDir = OpenDir(FailDir);
        ok(hDir != INVALID_HANDLE_VALUE, "%ls row %lu: open failed: %lu\n", Label, i, GetLastError());
        if (hDir == INVALID_HANDLE_VALUE)
            break;
        ResetEvent(Ov.hEvent);
        SetLastError(0xdeadbeef);
        Ret = ReadDirectoryChangesW(hDir, Buffer, sizeof(Buffer), FALSE, FILE_NOTIFY_CHANGE_FILE_NAME, NULL, &Ov, NULL);
        Error = GetLastError();
        if (Ret)
        {
            /* Pending: no failure injection */
            CancelIo(hDir);
            GetOverlappedResult(hDir, &Ov, &Done, TRUE);
            CloseHandle(hDir);
            if (i == 0)
            {
                CloseHandle(Ov.hEvent);
                return FALSE;
            }
            ok(0, "%ls row %lu: the watch did not fail\n", Label, i);
            continue;
        }
        ok(Error == ERROR_NO_SYSTEM_RESOURCES || Error == ERROR_NOT_ENOUGH_MEMORY || Error == ERROR_OUTOFMEMORY,
           "%ls row %lu: error %lu\n", Label, i, Error);
        Failed++;
        CloseHandle(hDir);
    }
    ok(Failed == ROUNDS, "%ls: %lu of %u watches failed\n", Label, Failed, ROUNDS);

    /* Another directory is watched */
    hDir = OpenDir(OkDir ? OkDir : RootDir);
    ok(hDir != INVALID_HANDLE_VALUE, "%ls: open failed: %lu\n", Label, GetLastError());
    if (hDir != INVALID_HANDLE_VALUE)
    {
        ResetEvent(Ov.hEvent);
        Ret = ReadDirectoryChangesW(hDir, Buffer, sizeof(Buffer), FALSE, FILE_NOTIFY_CHANGE_FILE_NAME, NULL, &Ov, NULL);
        ok(Ret, "%ls: ReadDirectoryChangesW failed: %lu\n", Label, GetLastError());
        if (OkDir)
        {
            _snwprintf(File, MAX_PATH, L"%ls\\new.txt", OkDir);
            hFile = CreateFileW(File, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
            ok(hFile != INVALID_HANDLE_VALUE, "%ls: CreateFileW failed: %lu\n", Label, GetLastError());
            if (hFile != INVALID_HANDLE_VALUE)
                CloseHandle(hFile);
            if (Ret)
                ok(WaitForSingleObject(Ov.hEvent, 10000) == WAIT_OBJECT_0, "%ls: no change reported\n", Label);
        }
        if (Ret)
        {
            CancelIo(hDir);
            GetOverlappedResult(hDir, &Ov, &Done, TRUE);
        }
        CloseHandle(hDir);
        if (OkDir)
            DeleteFileW(File);
    }

    CloseHandle(Ov.hEvent);
    return TRUE;
}

static
VOID
TestVolume(
    _In_ PCWSTR Root)
{
    WCHAR FailDir[MAX_PATH], OkDir[MAX_PATH], FsName[MAX_PATH], Label[MAX_PATH];
    BOOL Created, Injected;
    DWORD Pid = GetCurrentProcessId();

    if (!GetVolumeInformationW(Root, NULL, 0, NULL, NULL, NULL, FsName, ARRAYSIZE(FsName)))
        return;
    _snwprintf(Label, MAX_PATH, L"%ls (%ls)", Root, FsName);

    _snwprintf(FailDir, MAX_PATH, L"%ls%lu-FsRtlDbgFailNotify", Root, Pid);
    _snwprintf(OkDir, MAX_PATH, L"%ls%lu-NotifyChangeOk", Root, Pid);
    Created = CreateDirectoryW(FailDir, NULL) && CreateDirectoryW(OkDir, NULL);
    if (Created)
    {
        trace("%ls: rows on a writable volume\n", Label);
        Injected = RunRows(Label, FailDir, OkDir, Root);
        ok(RemoveDirectoryW(FailDir), "%ls: RemoveDirectoryW failed: %lu\n", Label, GetLastError());
        ok(RemoveDirectoryW(OkDir), "%ls: RemoveDirectoryW failed: %lu\n", Label, GetLastError());
    }
    else
    {
        /* Not writable: a directory prepared by the one who made the volume */
        RemoveDirectoryW(FailDir);
        RemoveDirectoryW(OkDir);
        _snwprintf(FailDir, MAX_PATH, L"%lsFsRtlDbgFailNotify", Root);
        if (GetFileAttributesW(FailDir) == INVALID_FILE_ATTRIBUTES)
        {
            skip("%ls: not writable and no FsRtlDbgFailNotify directory\n", Root);
            return;
        }
        trace("%ls: rows on a read-only volume\n", Label);
        Injected = RunRows(Label, FailDir, NULL, Root);
    }

    if (!Injected)
        skip("%ls: the watch pends (no failure injection in this build)\n", Label);
}

START_TEST(NotifyChangeFailure)
{
    WCHAR TempDir[MAX_PATH], Root[4];
    DWORD Drives, Type;
    ULONG i;

    ok(GetTempPathW(MAX_PATH, TempDir) != 0, "GetTempPathW failed: %lu\n", GetLastError());

    /* The volume of the temporary directory, in a directory of its own */
    {
        WCHAR FailDir[MAX_PATH], OkDir[MAX_PATH];
        DWORD Pid = GetCurrentProcessId();
        BOOL Injected;

        _snwprintf(FailDir, MAX_PATH, L"%ls%lu-FsRtlDbgFailNotify", TempDir, Pid);
        _snwprintf(OkDir, MAX_PATH, L"%ls%lu-NotifyChangeOk", TempDir, Pid);
        CreateDirectoryW(FailDir, NULL);
        CreateDirectoryW(OkDir, NULL);
        Injected = RunRows(L"temp", FailDir, OkDir, TempDir);
        if (!Injected)
            skip("The watch pends (no failure injection in this build)\n");
        ok(RemoveDirectoryW(FailDir), "RemoveDirectoryW failed: %lu\n", GetLastError());
        ok(RemoveDirectoryW(OkDir), "RemoveDirectoryW failed: %lu\n", GetLastError());
        if (!Injected)
            return;
    }

    /* Every other local volume */
    Drives = GetLogicalDrives();
    for (i = 0; i < 26; i++)
    {
        if (!(Drives & (1 << i)))
            continue;
        Root[0] = L'A' + i;
        Root[1] = L':';
        Root[2] = L'\\';
        Root[3] = UNICODE_NULL;
        if (towupper(TempDir[0]) == Root[0])
            continue;
        Type = GetDriveTypeW(Root);
        if (Type != DRIVE_FIXED && Type != DRIVE_CDROM && Type != DRIVE_REMOVABLE)
            continue;
        if (Root[0] == L'A' || Root[0] == L'B')
            continue;
        TestVolume(Root);
    }
}
