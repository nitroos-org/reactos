/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NTFS: deleting a file while a handle to one of its named streams is open
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@e2b.dev>
 */

#include "precomp.h"

/*
 * A file with a named stream; a handle H to the stream (read and write) is held open with a share mode; then the file is
 * deleted in one of three ways: DeleteFileW (DF), an open with DELETE and FILE_FLAG_DELETE_ON_CLOSE (DOC), or an open with
 * DELETE and a disposition (DISP).  Expected values: Windows Server 2022, measured.  Deleting the file deletes its streams, so
 * the stream's share mode decides: without FILE_SHARE_DELETE every way of deleting the file is refused with a sharing violation
 * (DOC and DISP already at the open) and nothing is deleted.
 */
#define DO_STREAM_BYTES 4096

static WCHAR DoFile[MAX_PATH], DoStream[MAX_PATH];

static BOOL MakeFileWithStream(PCWSTR Name)
{
    static CHAR Data[DO_STREAM_BYTES];
    HANDLE H;
    DWORD Done;

    NtPath(DoFile, Name);
    _snwprintf(DoStream, MAX_PATH - 1, L"%ls:s", DoFile);
    DoStream[MAX_PATH - 1] = 0;
    memset(Data, 's', sizeof(Data));
    H = CreateFileW(DoFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (H == INVALID_HANDLE_VALUE)
        return FALSE;
    WriteFile(H, "file", 4, &Done, NULL);
    CloseHandle(H);
    H = CreateFileW(DoStream, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (H == INVALID_HANDLE_VALUE)
        return FALSE;
    WriteFile(H, Data, sizeof(Data), &Done, NULL);
    CloseHandle(H);
    return TRUE;
}

static const struct
{
    DWORD Share;
    PCSTR Name;
} DoNoDeleteShares[] =
{
    { 0, "none" },
    { FILE_SHARE_READ, "read" },
    { FILE_SHARE_WRITE, "write" },
};

/* Without FILE_SHARE_DELETE on the stream: 3 ways x 3 share modes, each refused with error 32, nothing deleted. */
static VOID TestStreamWithoutShareDelete(VOID)
{
    ULONG s, Op;
    static const PCSTR OpName[3] = { "DF", "DOC", "DISP" };

    for (s = 0; s < RTL_NUMBER_OF(DoNoDeleteShares); s++)
    {
        for (Op = 0; Op < 3; Op++)
        {
            HANDLE H, D = INVALID_HANDLE_VALUE;
            BOOL Ok;
            DWORD Err;

            if (!MakeFileWithStream(L"delopen.txt"))
            {
                skip("%s %s: cannot make the file\n", OpName[Op], DoNoDeleteShares[s].Name);
                continue;
            }
            H = CreateFileW(DoStream, GENERIC_READ | GENERIC_WRITE, DoNoDeleteShares[s].Share, NULL, OPEN_EXISTING, 0, NULL);
            ok(H != INVALID_HANDLE_VALUE, "%s %s: stream open failed %lu\n", OpName[Op], DoNoDeleteShares[s].Name, GetLastError());
            if (H == INVALID_HANDLE_VALUE)
                continue;
            SetLastError(0xdeadbeef);
            if (Op == 0)
                Ok = DeleteFileW(DoFile);
            else
            {
                D = CreateFileW(DoFile, DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                                Op == 1 ? FILE_FLAG_DELETE_ON_CLOSE : 0, NULL);
                Ok = D != INVALID_HANDLE_VALUE;
            }
            Err = GetLastError();
            ok(!Ok, "%s %s: the delete (or the open for it) succeeded\n", OpName[Op], DoNoDeleteShares[s].Name);
            ok(Ok || Err == ERROR_SHARING_VIOLATION, "%s %s: error %lu, expected 32\n", OpName[Op], DoNoDeleteShares[s].Name, Err);
            if (D != INVALID_HANDLE_VALUE)
                CloseHandle(D);
            CloseHandle(H);
            ok(GetFileAttributesW(DoFile) != INVALID_FILE_ATTRIBUTES, "%s %s: the file was deleted after the handles closed\n",
               OpName[Op], DoNoDeleteShares[s].Name);
            DeleteFileW(DoFile);
        }
    }
}

static BOOL Listed(PCWSTR Path)
{
    WIN32_FIND_DATAW Fd;
    HANDLE F = FindFirstFileW(Path, &Fd);
    if (F == INVALID_HANDLE_VALUE)
        return FALSE;
    FindClose(F);
    return TRUE;
}

/* The state of the file: "gone" (not listed, open fails 2), "pending" (listed, open fails 5) or "open" (opens) */
static PCSTR FileState(VOID)
{
    HANDLE H = CreateFileW(DoFile, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    DWORD Err = GetLastError();
    if (H != INVALID_HANDLE_VALUE)
    {
        CloseHandle(H);
        return "open";
    }
    if (Err == ERROR_ACCESS_DENIED && Listed(DoFile))
        return "pending";
    if (Err == ERROR_FILE_NOT_FOUND && !Listed(DoFile))
        return "gone";
    return "other";
}

/*
 * With FILE_SHARE_DELETE on the stream (share "delete" or all three): a delete on close (DOC) and a disposition (DISP) are
 * accepted; the file is delete-pending (still listed, an open fails with error 5) from the disposition, or from the close of
 * the DOC handle, until the last handle of the file or of its stream closes, and is gone then.  Both close orders.
 */
static VOID TestStreamWithShareDelete(VOID)
{
    static const struct { DWORD Share; PCSTR Name; } Shares[] =
    {
        { FILE_SHARE_DELETE, "delete" },
        { FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, "all" },
    };
    ULONG s, Op, Order;

    for (s = 0; s < RTL_NUMBER_OF(Shares); s++)
    {
        for (Op = 1; Op < 3; Op++)
        {
            for (Order = 0; Order < 2; Order++)
            {
                PCSTR Tag = Op == 1 ? "DOC" : "DISP", Before = Order ? "H first" : "op first";
                HANDLE H, D;
                BOOL Ok = TRUE;

                if (!MakeFileWithStream(L"delopen.txt"))
                {
                    skip("%s %s %s: cannot make the file\n", Tag, Shares[s].Name, Before);
                    continue;
                }
                H = CreateFileW(DoStream, GENERIC_READ | GENERIC_WRITE, Shares[s].Share, NULL, OPEN_EXISTING, 0, NULL);
                ok(H != INVALID_HANDLE_VALUE, "%s %s %s: stream open failed %lu\n", Tag, Shares[s].Name, Before, GetLastError());
                if (H == INVALID_HANDLE_VALUE)
                    continue;
                D = CreateFileW(DoFile, DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                                Op == 1 ? FILE_FLAG_DELETE_ON_CLOSE : 0, NULL);
                ok(D != INVALID_HANDLE_VALUE, "%s %s %s: the open for DELETE failed %lu\n", Tag, Shares[s].Name, Before, GetLastError());
                if (D == INVALID_HANDLE_VALUE)
                {
                    CloseHandle(H);
                    DeleteFileW(DoFile);
                    continue;
                }
                if (Op == 2)
                {
                    FILE_DISPOSITION_INFORMATION Disp = { TRUE };
                    IO_STATUS_BLOCK Iosb;
                    NTSTATUS Status = NtSetInformationFile(D, &Iosb, &Disp, sizeof(Disp), FileDispositionInformation);
                    Ok = NT_SUCCESS(Status);
                    ok(Ok, "DISP %s %s: the disposition failed 0x%08lx\n", Shares[s].Name, Before, Status);
                    ok(!strcmp(FileState(), "pending"), "DISP %s %s: after the disposition: %s, expected pending\n",
                       Shares[s].Name, Before, FileState());
                }
                if (Order == 0)
                {
                    CloseHandle(D);
                    ok(!strcmp(FileState(), Ok ? "pending" : "open"), "%s %s %s: after the delete handle closed: %s\n", Tag,
                       Shares[s].Name, Before, FileState());
                    CloseHandle(H);
                }
                else
                {
                    CloseHandle(H);
                    ok(!strcmp(FileState(), Op == 1 ? "open" : "pending"), "%s %s %s: after the stream handle closed: %s\n", Tag,
                       Shares[s].Name, Before, FileState());
                    CloseHandle(D);
                }
                ok(!strcmp(FileState(), Ok ? "gone" : "open"), "%s %s %s: after the last close: %s, expected gone\n", Tag,
                   Shares[s].Name, Before, FileState());
                DeleteFileW(DoFile);
            }
        }
    }
}

/*
 * Not a Windows row: the stream handle wrote 256 KB that is still in the cache when it closes, after the file's delete-on-close
 * handle: the deferred delete meets the stream's data being written (by the close or by the lazy writer later) and still
 * removes the file.
 */
static VOID TestDeferredDeleteWithDirtyStream(VOID)
{
    static CHAR Data[256 * 1024];
    HANDLE H, D;
    DWORD Done, Tries;
    BOOL Gone = FALSE;

    memset(Data, 'd', sizeof(Data));
    if (!MakeFileWithStream(L"delopen.txt"))
    {
        skip("dirty stream: cannot make the file\n");
        return;
    }
    H = CreateFileW(DoStream, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                    OPEN_EXISTING, 0, NULL);
    ok(H != INVALID_HANDLE_VALUE, "dirty stream: stream open failed %lu\n", GetLastError());
    if (H == INVALID_HANDLE_VALUE)
        return;
    D = CreateFileW(DoFile, DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                    FILE_FLAG_DELETE_ON_CLOSE, NULL);
    ok(D != INVALID_HANDLE_VALUE, "dirty stream: the delete-on-close open failed %lu\n", GetLastError());
    ok(WriteFile(H, Data, sizeof(Data), &Done, NULL) && Done == sizeof(Data), "dirty stream: write failed %lu\n", GetLastError());
    if (D != INVALID_HANDLE_VALUE)
        CloseHandle(D);
    CloseHandle(H);
    for (Tries = 0; Tries < 20 && !Gone; Tries++)
    {
        Gone = !strcmp(FileState(), "gone");
        if (!Gone)
            Sleep(100);
    }
    ok(Gone, "dirty stream: the file is %s after the last close, expected gone\n", FileState());
    DeleteFileW(DoFile);
}

/*
 * With FILE_SHARE_DELETE on the stream, DeleteFileW (a POSIX delete) succeeds and the name is gone at once while the stream
 * handle stays open; the file is not seen again after that handle closes.
 */
static VOID TestDeleteFileWithShareDelete(VOID)
{
    static const struct { DWORD Share; PCSTR Name; } Shares[] =
    {
        { FILE_SHARE_DELETE, "delete" },
        { FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, "all" },
    };
    ULONG s;

    for (s = 0; s < RTL_NUMBER_OF(Shares); s++)
    {
        HANDLE H;
        BOOL Ok;

        if (!MakeFileWithStream(L"delopen.txt"))
        {
            skip("DF %s: cannot make the file\n", Shares[s].Name);
            continue;
        }
        H = CreateFileW(DoStream, GENERIC_READ | GENERIC_WRITE, Shares[s].Share, NULL, OPEN_EXISTING, 0, NULL);
        ok(H != INVALID_HANDLE_VALUE, "DF %s: stream open failed %lu\n", Shares[s].Name, GetLastError());
        if (H == INVALID_HANDLE_VALUE)
            continue;
        Ok = DeleteFileW(DoFile);
        ok(Ok, "DF %s: DeleteFile failed %lu\n", Shares[s].Name, GetLastError());
        ok(!strcmp(FileState(), "gone"), "DF %s: after DeleteFile: %s, expected gone\n", Shares[s].Name, FileState());
        CloseHandle(H);
        ok(!strcmp(FileState(), "gone"), "DF %s: after the stream handle closed: %s, expected gone\n", Shares[s].Name, FileState());
        DeleteFileW(DoFile);
    }
}

/*
 * Not measured on Windows: a DIRECTORY with a named stream whose handle is open.  The delete of the directory is refused with a
 * sharing violation whatever the stream's share mode (RemoveDirectory, and a disposition through an open for DELETE), the
 * directory stays, and it can be removed once the stream handle is closed.  This pins the refusal: a delete accepted here
 * would be given up at the directory's last cleanup (the deferred delete is for files only).
 */
static VOID TestDirectoryWithOpenStream(VOID)
{
    static const struct { DWORD Share; PCSTR Name; } Shares[] =
    {
        { 0, "none" },
        { FILE_SHARE_DELETE, "delete" },
        { FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, "all" },
    };
    WCHAR Dir[MAX_PATH], Stream[MAX_PATH];
    ULONG s, Op;

    NtPath(Dir, L"delopendir");
    _snwprintf(Stream, MAX_PATH - 1, L"%ls:s", Dir);
    Stream[MAX_PATH - 1] = 0;
    for (s = 0; s < RTL_NUMBER_OF(Shares); s++)
    {
        for (Op = 0; Op < 2; Op++)
        {
            PCSTR Tag = Op ? "dir DISP" : "dir RD";
            HANDLE H, D;
            DWORD Done, Err;
            BOOL Ok;

            if (!CreateDirectoryW(Dir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
            {
                skip("%s %s: cannot make the directory %lu\n", Tag, Shares[s].Name, GetLastError());
                continue;
            }
            H = CreateFileW(Stream, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
            if (H == INVALID_HANDLE_VALUE)
            {
                skip("%s %s: cannot make the directory's stream %lu\n", Tag, Shares[s].Name, GetLastError());
                RemoveDirectoryW(Dir);
                continue;
            }
            WriteFile(H, "stream", 6, &Done, NULL);
            CloseHandle(H);
            H = CreateFileW(Stream, GENERIC_READ | GENERIC_WRITE, Shares[s].Share, NULL, OPEN_EXISTING, 0, NULL);
            ok(H != INVALID_HANDLE_VALUE, "%s %s: stream open failed %lu\n", Tag, Shares[s].Name, GetLastError());
            if (H == INVALID_HANDLE_VALUE)
                continue;
            SetLastError(0xdeadbeef);
            if (Op == 0)
            {
                Ok = RemoveDirectoryW(Dir);
                Err = GetLastError();
            }
            else
            {
                FILE_DISPOSITION_INFORMATION Disp = { TRUE };
                IO_STATUS_BLOCK Iosb;
                NTSTATUS Status = STATUS_UNSUCCESSFUL;
                D = CreateFileW(Dir, DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                                FILE_FLAG_BACKUP_SEMANTICS, NULL);
                Err = GetLastError();
                if (D != INVALID_HANDLE_VALUE)
                {
                    Status = NtSetInformationFile(D, &Iosb, &Disp, sizeof(Disp), FileDispositionInformation);
                    Err = Status == STATUS_SHARING_VIOLATION ? ERROR_SHARING_VIOLATION : RtlNtStatusToDosError(Status);
                    CloseHandle(D);
                }
                Ok = NT_SUCCESS(Status);
            }
            ok(!Ok, "%s %s: the delete of the directory succeeded\n", Tag, Shares[s].Name);
            ok(Ok || Err == ERROR_SHARING_VIOLATION, "%s %s: error %lu, expected 32\n", Tag, Shares[s].Name, Err);
            CloseHandle(H);
            ok(GetFileAttributesW(Dir) != INVALID_FILE_ATTRIBUTES, "%s %s: the directory is gone after the stream closed\n",
               Tag, Shares[s].Name);
            ok(RemoveDirectoryW(Dir), "%s %s: RemoveDirectory after the stream closed failed %lu\n", Tag, Shares[s].Name,
               GetLastError());
        }
    }
}

START_TEST(NtfsDeleteOpenStream)
{
    if (!NtInit("NtfsDeleteOpenStream"))
        return;
    TestStreamWithoutShareDelete();
    TestStreamWithShareDelete();
    TestDeferredDeleteWithDirtyStream();
    TestDeleteFileWithShareDelete();
    TestDirectoryWithOpenStream();
    NtCleanup();
}
