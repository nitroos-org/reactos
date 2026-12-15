/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     CopyFileW over an existing file: what the target holds when the copy works and when it is refused
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Everything expected here was measured on Windows 10 22H2 (build 19045), and the test passes there. A copy that
 * is refused because the target cannot be written (read-only, hidden, open without share-write) or because it
 * exists leaves the target as it was. A copy that fails half way because the source cannot be read removes the
 * target. On a volume that is too full for the new data a copy or move over an existing file fails with "not enough
 * space" and the target is kept (the space of the old data counts); that needs a second, small volume, so it is
 * checked by the script run by hand and not here.
 */

#include "precomp.h"

#define SMALL 1000
#define LARGE 200000

static WCHAR g_Dir[MAX_PATH];

static void Path(PWCHAR Out, PCWSTR Name)
{
    StringCbPrintfW(Out, MAX_PATH * sizeof(WCHAR), L"%s\\%s", g_Dir, Name);
}

static void MakeFile(PCWSTR Name, DWORD Size, CHAR Fill)
{
    WCHAR Full[MAX_PATH];
    HANDLE File;
    DWORD Written;
    PCHAR Buf = HeapAlloc(GetProcessHeap(), 0, Size ? Size : 1);

    Path(Full, Name);
    SetFileAttributesW(Full, FILE_ATTRIBUTE_NORMAL);
    File = CreateFileW(Full, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File != INVALID_HANDLE_VALUE)
    {
        memset(Buf, Fill, Size);
        WriteFile(File, Buf, Size, &Written, NULL);
        CloseHandle(File);
    }
    HeapFree(GetProcessHeap(), 0, Buf);
}

/* The size of the file, and whether all of its bytes are Fill; -1 when it is not there */
static LONG Check(PCWSTR Name, CHAR Fill, PBOOL pAllFill)
{
    WCHAR Full[MAX_PATH];
    HANDLE File;
    DWORD Read = 0, i;
    PCHAR Buf = HeapAlloc(GetProcessHeap(), 0, LARGE + 1);
    LONG Ret = -1;

    Path(Full, Name);
    File = CreateFileW(Full, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                       OPEN_EXISTING, 0, NULL);
    *pAllFill = FALSE;
    if (File != INVALID_HANDLE_VALUE)
    {
        ReadFile(File, Buf, LARGE + 1, &Read, NULL);
        CloseHandle(File);
        Ret = Read;
        *pAllFill = TRUE;
        for (i = 0; i < Read; i++)
        {
            if (Buf[i] != Fill)
                *pAllFill = FALSE;
        }
    }
    HeapFree(GetProcessHeap(), 0, Buf);
    return Ret;
}

static void ExpectTarget(PCSTR Case, LONG Size, CHAR Fill)
{
    BOOL AllFill;
    LONG Got = Check(L"t.bin", Fill, &AllFill);

    ok(Got == Size, "%s: the target has %ld bytes, wanted %ld\n", Case, Got, Size);
    if (Size > 0)
        ok(AllFill, "%s: the bytes of the target are not all '%c'\n", Case, Fill);
}

/* A handle that is already open on the target: what it asks for and shares decides whether the copy goes on */
static void HolderRow(PCSTR Name, DWORD Access, DWORD Share, BOOL Works)
{
    WCHAR Src[MAX_PATH], Dst[MAX_PATH];
    HANDLE Holder;
    BOOL Ret;
    DWORD Error;

    Path(Src, L"src.bin");
    Path(Dst, L"t.bin");
    MakeFile(L"src.bin", 3000, 'N');
    MakeFile(L"t.bin", 2000, 'O');
    Holder = CreateFileW(Dst, Access, Share, NULL, OPEN_EXISTING, 0, NULL);
    if (Holder == INVALID_HANDLE_VALUE)
    {
        skip("%s: cannot open the target, error %lu\n", Name, GetLastError());
        return;
    }
    SetLastError(0);
    Ret = CopyFileW(Src, Dst, FALSE);
    Error = GetLastError();
    CloseHandle(Holder);
    if (Works)
    {
        ok(Ret, "%s: the copy failed, error %lu\n", Name, Error);
        ExpectTarget(Name, 3000, 'N');
    }
    else
    {
        ok(!Ret && Error == ERROR_SHARING_VIOLATION, "%s: %d, error %lu\n", Name, Ret, Error);
        ExpectTarget(Name, 2000, 'O');
    }
}

static BOOL g_Probed;
static DWORD g_ProbeRead, g_ProbeWrite, g_ProbeAttr;
static WCHAR g_ProbePath[MAX_PATH];

static DWORD CALLBACK ProbeRoutine(LARGE_INTEGER TotalSize, LARGE_INTEGER TotalTransferred,
                                   LARGE_INTEGER StreamSize, LARGE_INTEGER StreamTransferred,
                                   DWORD StreamNumber, DWORD Reason, HANDLE Source, HANDLE Dest, LPVOID Data)
{
    HANDLE File;
    const DWORD All = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

    if (g_Probed)
        return PROGRESS_CONTINUE;
    g_Probed = TRUE;
    File = CreateFileW(g_ProbePath, GENERIC_READ, All, NULL, OPEN_EXISTING, 0, NULL);
    g_ProbeRead = (File == INVALID_HANDLE_VALUE) ? GetLastError() : 0;
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
    File = CreateFileW(g_ProbePath, GENERIC_WRITE, All, NULL, OPEN_EXISTING, 0, NULL);
    g_ProbeWrite = (File == INVALID_HANDLE_VALUE) ? GetLastError() : 0;
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
    File = CreateFileW(g_ProbePath, FILE_READ_ATTRIBUTES, 0, NULL, OPEN_EXISTING, 0, NULL);
    g_ProbeAttr = (File == INVALID_HANDLE_VALUE) ? GetLastError() : 0;
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
    return PROGRESS_CONTINUE;
}

START_TEST(CopyOverExisting)
{
    WCHAR Src[MAX_PATH], Dst[MAX_PATH], Tmp[MAX_PATH];
    HANDLE File;
    BOOL Ret;
    DWORD Error;

    GetTempPathW(_countof(Tmp), Tmp);
    StringCbPrintfW(g_Dir, sizeof(g_Dir), L"%sCopyOverExisting%lu", Tmp, GetCurrentProcessId());
    if (!CreateDirectoryW(g_Dir, NULL))
    {
        skip("no test directory\n");
        return;
    }
    Path(Src, L"src.bin");
    Path(Dst, L"t.bin");

    /* a copy that works makes the target the source, larger or smaller than it was */
    MakeFile(L"src.bin", LARGE, 'B');
    MakeFile(L"t.bin", SMALL, 'O');
    Ret = CopyFileW(Src, Dst, FALSE);
    ok(Ret, "larger over smaller failed, error %lu\n", GetLastError());
    ExpectTarget("larger over smaller", LARGE, 'B');

    MakeFile(L"src.bin", SMALL, 'B');
    MakeFile(L"t.bin", LARGE, 'O');
    Ret = CopyFileW(Src, Dst, FALSE);
    ok(Ret, "smaller over larger failed, error %lu\n", GetLastError());
    ExpectTarget("smaller over larger", SMALL, 'B');

    /* the same size, and an empty source and target */
    MakeFile(L"src.bin", SMALL, 'B');
    MakeFile(L"t.bin", SMALL, 'O');
    Ret = CopyFileW(Src, Dst, FALSE);
    ok(Ret, "same size failed, error %lu\n", GetLastError());
    ExpectTarget("same size", SMALL, 'B');
    MakeFile(L"src.bin", 0, 'B');
    MakeFile(L"t.bin", SMALL, 'O');
    Ret = CopyFileW(Src, Dst, FALSE);
    ok(Ret, "empty over a file failed, error %lu\n", GetLastError());
    ExpectTarget("empty over a file", 0, 'B');

    /* the target is there and the call says not to replace it */
    MakeFile(L"src.bin", SMALL, 'B');
    MakeFile(L"t.bin", 2000, 'O');
    SetLastError(0);
    Ret = CopyFileW(Src, Dst, TRUE);
    Error = GetLastError();
    ok(!Ret && Error == ERROR_FILE_EXISTS, "fail if exists: %d, error %lu\n", Ret, Error);
    ExpectTarget("fail if exists", 2000, 'O');

    /* a target that cannot be written is kept */
    MakeFile(L"t.bin", 2000, 'O');
    SetFileAttributesW(Dst, FILE_ATTRIBUTE_READONLY);
    SetLastError(0);
    Ret = CopyFileW(Src, Dst, FALSE);
    Error = GetLastError();
    ok(!Ret && Error == ERROR_ACCESS_DENIED, "read-only target: %d, error %lu\n", Ret, Error);
    ExpectTarget("read-only target", 2000, 'O');

    MakeFile(L"t.bin", 2000, 'O');
    SetFileAttributesW(Dst, FILE_ATTRIBUTE_HIDDEN);
    SetLastError(0);
    Ret = CopyFileW(Src, Dst, FALSE);
    Error = GetLastError();
    ok(!Ret && Error == ERROR_ACCESS_DENIED, "hidden target: %d, error %lu\n", Ret, Error);
    ExpectTarget("hidden target", 2000, 'O');

    MakeFile(L"t.bin", 2000, 'O');
    File = CreateFileW(Dst, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    SetLastError(0);
    Ret = CopyFileW(Src, Dst, FALSE);
    Error = GetLastError();
    ok(!Ret && Error == ERROR_SHARING_VIOLATION, "target open without share-write: %d, error %lu\n", Ret, Error);
    CloseHandle(File);
    ExpectTarget("target open without share-write", 2000, 'O');

    MakeFile(L"t.bin", 2000, 'O');
    File = CreateFileW(Dst, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    SetLastError(0);
    Ret = MoveFileExW(Src, Dst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED);
    Error = GetLastError();
    ok(!Ret && Error == ERROR_ACCESS_DENIED, "move over a target open without share-write: %d, error %lu\n", Ret, Error);
    CloseHandle(File);
    ExpectTarget("move over a target open without share-write", 2000, 'O');

    /*
     * Another handle is on the target when the copy starts (measured on Windows 10). One that reads or writes it
     * lets the copy go on only when it shares write access; reading alone or deleting is not enough. One that may
     * delete the target stops the copy whatever it shares. One that asks for the attributes only never counts.
     */
    HolderRow("holder read, shares write", GENERIC_READ, FILE_SHARE_WRITE, TRUE);
    HolderRow("holder read, shares read and write", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, TRUE);
    HolderRow("holder read, shares write and delete", GENERIC_READ, FILE_SHARE_WRITE | FILE_SHARE_DELETE, TRUE);
    HolderRow("holder read, shares nothing", GENERIC_READ, 0, FALSE);
    HolderRow("holder read, shares delete", GENERIC_READ, FILE_SHARE_DELETE, FALSE);
    HolderRow("holder read, shares read and delete", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, FALSE);
    HolderRow("holder write, shares write", GENERIC_WRITE, FILE_SHARE_WRITE, TRUE);
    HolderRow("holder write, shares read", GENERIC_WRITE, FILE_SHARE_READ, FALSE);
    HolderRow("holder read and write, shares write", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_WRITE, TRUE);
    HolderRow("holder read and write, shares all", GENERIC_READ | GENERIC_WRITE,
              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, TRUE);
    HolderRow("holder read and write, shares read", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, FALSE);
    HolderRow("holder delete, shares read and write", DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE, FALSE);
    HolderRow("holder delete, shares all", DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FALSE);
    HolderRow("holder attributes only, shares nothing", FILE_READ_ATTRIBUTES, 0, TRUE);

    /* While the copy runs nobody else can read or write the target; a handle for the attributes can still open it */
    MakeFile(L"src.bin", 3000, 'N');
    MakeFile(L"t.bin", 2000, 'O');
    g_Probed = FALSE;
    StringCbCopyW(g_ProbePath, sizeof(g_ProbePath), Dst);
    SetLastError(0);
    Ret = CopyFileExW(Src, Dst, ProbeRoutine, NULL, NULL, 0);
    ok(Ret, "copy with a progress routine failed, error %lu\n", GetLastError());
    ok(g_Probed, "the progress routine was not called\n");
    if (g_Probed)
    {
        ok(g_ProbeRead == ERROR_SHARING_VIOLATION, "read open of the target during the copy: error %lu\n", g_ProbeRead);
        ok(g_ProbeWrite == ERROR_SHARING_VIOLATION, "write open of the target during the copy: error %lu\n", g_ProbeWrite);
        ok(g_ProbeAttr == 0, "attribute open of the target during the copy: error %lu\n", g_ProbeAttr);
    }
    ExpectTarget("copy with a progress routine", 3000, 'N');

    /* a read that fails half way (a locked range of the source) takes the target away */
    MakeFile(L"src.bin", LARGE, 'B');
    MakeFile(L"t.bin", SMALL, 'O');
    File = CreateFileW(Src, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (File != INVALID_HANDLE_VALUE && LockFile(File, LARGE / 2, 0, 1000, 0))
    {
        SetLastError(0);
        Ret = CopyFileW(Src, Dst, FALSE);
        Error = GetLastError();
        ok(!Ret && Error == ERROR_LOCK_VIOLATION, "locked source: %d, error %lu\n", Ret, Error);
        UnlockFile(File, LARGE / 2, 0, 1000, 0);
        ExpectTarget("locked source", -1, 'O');
    }
    else
    {
        skip("cannot lock the source\n");
    }
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);

    /* clean up */
    DeleteFileW(Src);
    SetFileAttributesW(Dst, FILE_ATTRIBUTE_NORMAL);
    DeleteFileW(Dst);
    RemoveDirectoryW(g_Dir);
}
