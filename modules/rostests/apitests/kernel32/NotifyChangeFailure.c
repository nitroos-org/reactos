/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test ReadDirectoryChangesW when the directory's notification state cannot be allocated
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@e2b.dev>
 *
 * Debug builds of the kernel cannot allocate the notification state of a directory whose name ends in
 * FsRtlDbgFailNotify (FsRtlNotifyFullChangeDirectory raises then, as it does when the paged pool is short). A watch of
 * such a directory must fail, every time; a watch of another directory must report a file created in it. Before the
 * fix the file system let the exception out of its dispatch routine (a kernel stop). Without the hook (Release builds)
 * the first watch pends and the rows are skipped.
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

START_TEST(NotifyChangeFailure)
{
    WCHAR TempDir[MAX_PATH], FailDir[MAX_PATH], OkDir[MAX_PATH], File[MAX_PATH];
    DWORD Buffer[256], Done, Error;
    OVERLAPPED Ov;
    HANDLE hDir, hFile;
    ULONG i, Failed = 0;
    BOOL Ret;

    ok(GetTempPathW(MAX_PATH, TempDir) != 0, "GetTempPathW failed: %lu\n", GetLastError());
    _snwprintf(FailDir, MAX_PATH, L"%ls%lu-FsRtlDbgFailNotify", TempDir, GetCurrentProcessId());
    _snwprintf(OkDir, MAX_PATH, L"%ls%lu-NotifyChangeOk", TempDir, GetCurrentProcessId());
    CreateDirectoryW(FailDir, NULL);
    CreateDirectoryW(OkDir, NULL);

    ZeroMemory(&Ov, sizeof(Ov));
    Ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);

    for (i = 0; i < ROUNDS; i++)
    {
        hDir = OpenDir(FailDir);
        ok(hDir != INVALID_HANDLE_VALUE, "row %lu: open failed: %lu\n", i, GetLastError());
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
                skip("The watch pends (no failure injection in this build)\n");
                goto Cleanup;
            }
            ok(0, "row %lu: the watch did not fail\n", i);
            continue;
        }
        ok(Error == ERROR_NO_SYSTEM_RESOURCES || Error == ERROR_NOT_ENOUGH_MEMORY || Error == ERROR_OUTOFMEMORY,
           "row %lu: error %lu\n", i, Error);
        Failed++;
        CloseHandle(hDir);
    }
    ok(Failed == ROUNDS, "%lu of %u watches failed\n", Failed, ROUNDS);

    /* Another directory is watched */
    hDir = OpenDir(OkDir);
    ok(hDir != INVALID_HANDLE_VALUE, "open failed: %lu\n", GetLastError());
    if (hDir != INVALID_HANDLE_VALUE)
    {
        ResetEvent(Ov.hEvent);
        Ret = ReadDirectoryChangesW(hDir, Buffer, sizeof(Buffer), FALSE, FILE_NOTIFY_CHANGE_FILE_NAME, NULL, &Ov, NULL);
        ok(Ret, "ReadDirectoryChangesW failed: %lu\n", GetLastError());
        _snwprintf(File, MAX_PATH, L"%ls\\new.txt", OkDir);
        hFile = CreateFileW(File, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        ok(hFile != INVALID_HANDLE_VALUE, "CreateFileW failed: %lu\n", GetLastError());
        if (hFile != INVALID_HANDLE_VALUE)
            CloseHandle(hFile);
        if (Ret)
        {
            ok(WaitForSingleObject(Ov.hEvent, 10000) == WAIT_OBJECT_0, "no change reported\n");
            CancelIo(hDir);
            GetOverlappedResult(hDir, &Ov, &Done, TRUE);
        }
        CloseHandle(hDir);
        DeleteFileW(File);
    }

Cleanup:
    CloseHandle(Ov.hEvent);
    ok(RemoveDirectoryW(FailDir), "RemoveDirectoryW failed: %lu\n", GetLastError());
    ok(RemoveDirectoryW(OkDir), "RemoveDirectoryW failed: %lu\n", GetLastError());
}
