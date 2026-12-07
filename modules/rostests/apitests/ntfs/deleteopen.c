/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NTFS: deleting a file while a handle to one of its named streams is open
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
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

static BOOL Exists(PCWSTR Path)
{
    return GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES;
}

/* TRUE when Path is not there: GetFileAttributes and an open fail with error 2 and (a file or directory) it is not listed */
static BOOL NotFound(PCWSTR Path)
{
    PCWSTR Last = wcsrchr(Path, L'\\');
    HANDLE H;
    DWORD Err;
    if (GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES || GetLastError() != ERROR_FILE_NOT_FOUND)
        return FALSE;
    H = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                    FILE_FLAG_BACKUP_SEMANTICS, NULL);
    Err = GetLastError();
    if (H != INVALID_HANDLE_VALUE)
    {
        CloseHandle(H);
        return FALSE;
    }
    return Err == ERROR_FILE_NOT_FOUND && ((Last && wcschr(Last, L':')) || !Listed(Path));
}

/*
 * Windows Server 2022, measured: the file has a named stream whose handle (read and write) does not share delete (share read
 * and write, or none).  Renaming the file in its directory (a) or to another directory (b) and opening it for DELETE (c, so no
 * rename through such a handle either) fail with error 32 and the file stays with its stream; with a second name h (a hard
 * link), DeleteFile(h) succeeds and the file stays (d1), DeleteFile of the name the stream was opened by fails with error 32
 * and both names stay (d2); a new hard link to the file succeeds (e).
 */
static VOID TestNamesWithStreamWithoutShareDelete(VOID)
{
    static const struct { DWORD Share; PCSTR Name; } Shares[] =
    {
        { FILE_SHARE_READ | FILE_SHARE_WRITE, "RW" },
        { 0, "NONE" },
    };
    static const PCSTR RowName[6] = { "a", "b", "c", "d1", "d2", "e" };
    WCHAR Link[MAX_PATH], Moved[MAX_PATH], SubDir[MAX_PATH], MovedOther[MAX_PATH], NewLink[MAX_PATH];
    ULONG s, Row;

    NtPath(Link, L"delopen-h.txt");
    NtPath(Moved, L"delopen-g.txt");
    NtPath(NewLink, L"delopen-n.txt");
    NtPath(SubDir, L"delopensub");
    _snwprintf(MovedOther, MAX_PATH - 1, L"%ls\\g.txt", SubDir);
    MovedOther[MAX_PATH - 1] = 0;
    CreateDirectoryW(SubDir, NULL);
    for (s = 0; s < RTL_NUMBER_OF(Shares); s++)
    {
        for (Row = 0; Row < RTL_NUMBER_OF(RowName); Row++)
        {
            HANDLE H, D;
            BOOL Ok = FALSE;
            DWORD Err;

            if (!MakeFileWithStream(L"delopen.txt") || (Row >= 3 && Row <= 4 && !CreateHardLinkW(Link, DoFile, NULL)))
            {
                skip("G1 %s %s: cannot make the file %lu\n", Shares[s].Name, RowName[Row], GetLastError());
                DeleteFileW(DoFile);
                continue;
            }
            H = CreateFileW(DoStream, GENERIC_READ | GENERIC_WRITE, Shares[s].Share, NULL, OPEN_EXISTING, 0, NULL);
            ok(H != INVALID_HANDLE_VALUE, "G1 %s %s: stream open failed %lu\n", Shares[s].Name, RowName[Row], GetLastError());
            if (H == INVALID_HANDLE_VALUE)
            {
                DeleteFileW(Link);
                DeleteFileW(DoFile);
                continue;
            }
            SetLastError(0xdeadbeef);
            switch (Row)
            {
            case 0: Ok = MoveFileExW(DoFile, Moved, 0); break;
            case 1: Ok = MoveFileExW(DoFile, MovedOther, 0); break;
            case 2:
                D = CreateFileW(DoFile, DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
                Ok = D != INVALID_HANDLE_VALUE;
                if (Ok)
                    CloseHandle(D);
                break;
            case 3: Ok = DeleteFileW(Link); break;
            case 4: Ok = DeleteFileW(DoFile); break;
            case 5: Ok = CreateHardLinkW(NewLink, DoFile, NULL); break;
            }
            Err = GetLastError();
            if (Row == 3 || Row == 5)
            {
                ok(Ok, "G1 %s %s: failed %lu, expected success\n", Shares[s].Name, RowName[Row], Err);
                ok(Exists(DoFile), "G1 %s %s: the file is gone\n", Shares[s].Name, RowName[Row]);
                if (Row == 3)
                    ok(!Exists(Link), "G1 %s d1: the removed name is still there\n", Shares[s].Name);
                else
                    ok(Exists(NewLink), "G1 %s e: the new name is not there\n", Shares[s].Name);
            }
            else
            {
                ok(!Ok, "G1 %s %s: succeeded, expected error 32\n", Shares[s].Name, RowName[Row]);
                ok(Ok || Err == ERROR_SHARING_VIOLATION, "G1 %s %s: error %lu, expected 32\n", Shares[s].Name, RowName[Row], Err);
                ok(Exists(DoFile), "G1 %s %s: the file is not there under its name\n", Shares[s].Name, RowName[Row]);
                if (Row == 4)
                    ok(Exists(Link), "G1 %s d2: the other name is gone\n", Shares[s].Name);
                if (Row <= 1)
                    ok(!Exists(Row ? MovedOther : Moved), "G1 %s %s: the new name is there\n", Shares[s].Name, RowName[Row]);
            }
            CloseHandle(H);
            if (Row != 3)
            {
                /* the stream is intact under the file's name */
                H = CreateFileW(DoStream, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
                ok(H != INVALID_HANDLE_VALUE && GetFileSize(H, NULL) == DO_STREAM_BYTES, "G1 %s %s: the stream is not intact %lu\n",
                   Shares[s].Name, RowName[Row], GetLastError());
                if (H != INVALID_HANDLE_VALUE)
                    CloseHandle(H);
            }
            DeleteFileW(Moved);
            DeleteFileW(MovedOther);
            DeleteFileW(Link);
            DeleteFileW(NewLink);
            DeleteFileW(DoFile);
        }
    }
    RemoveDirectoryW(SubDir);
}

/*
 * Windows Server 2022, measured: a DIRECTORY d with a named stream whose handle (read and write) is open.
 * Without share delete (share read and write): RemoveDirectory(d) (rd), an open of d with DELETE and delete-on-close (doc) and
 * a rename of d (ren) fail with error 32; d stays after the stream handle closed.
 * With share delete (read, write and delete): RemoveDirectory(d) succeeds and d is gone at once (rd); a delete-on-close handle
 * of d closed before the stream handle leaves d delete-pending (listed, an open of its stream fails with error 5) until the
 * stream handle closes, then d is gone (doc dir first); closed after it, d is gone after both (doc stream first); a rename of
 * d succeeds (ren).
 */
static VOID TestDirectoryWithOpenStream(VOID)
{
    static const PCSTR RowName[7] = { "RW rd", "RW doc", "RW ren", "RWD rd", "RWD doc dir first", "RWD doc stream first",
                                      "RWD ren" };
    /* 0 RemoveDirectory, 1 delete-on-close open, 2 rename */
    static const UCHAR RowOp[7] = { 0, 1, 2, 0, 1, 1, 2 };
    WCHAR Dir[MAX_PATH], Stream[MAX_PATH], Renamed[MAX_PATH];
    ULONG Row;

    NtPath(Dir, L"delopendir");
    NtPath(Renamed, L"delopendir-e");
    _snwprintf(Stream, MAX_PATH - 1, L"%ls:s", Dir);
    Stream[MAX_PATH - 1] = 0;
    for (Row = 0; Row < RTL_NUMBER_OF(RowName); Row++)
    {
        PCSTR Tag = RowName[Row];
        DWORD Share = Row < 3 ? FILE_SHARE_READ | FILE_SHARE_WRITE : FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
        HANDLE H, D = INVALID_HANDLE_VALUE;
        DWORD Done, Err;
        BOOL Ok = FALSE;

        if (!CreateDirectoryW(Dir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
        {
            skip("G3 %s: cannot make the directory %lu\n", Tag, GetLastError());
            continue;
        }
        H = CreateFileW(Stream, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (H == INVALID_HANDLE_VALUE)
        {
            skip("G3 %s: cannot make the directory's stream %lu\n", Tag, GetLastError());
            RemoveDirectoryW(Dir);
            continue;
        }
        WriteFile(H, "stream", 6, &Done, NULL);
        CloseHandle(H);
        H = CreateFileW(Stream, GENERIC_READ | GENERIC_WRITE, Share, NULL, OPEN_EXISTING, 0, NULL);
        ok(H != INVALID_HANDLE_VALUE, "G3 %s: stream open failed %lu\n", Tag, GetLastError());
        if (H == INVALID_HANDLE_VALUE)
        {
            RemoveDirectoryW(Dir);
            continue;
        }
        SetLastError(0xdeadbeef);
        switch (RowOp[Row])
        {
        case 0:
            Ok = RemoveDirectoryW(Dir);
            break;
        case 1:
            D = CreateFileW(Dir, DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_DELETE_ON_CLOSE, NULL);
            Ok = D != INVALID_HANDLE_VALUE;
            break;
        case 2:
            Ok = MoveFileExW(Dir, Renamed, 0);
            break;
        }
        Err = GetLastError();
        if (Row < 3)
        {
            ok(!Ok, "G3 %s: succeeded, expected error 32\n", Tag);
            ok(Ok || Err == ERROR_SHARING_VIOLATION, "G3 %s: error %lu, expected 32\n", Tag, Err);
            if (D != INVALID_HANDLE_VALUE)
                CloseHandle(D);
            CloseHandle(H);
            ok(Exists(Dir), "G3 %s: the directory is gone after the stream closed\n", Tag);
        }
        else
        {
            ok(Ok, "G3 %s: failed %lu, expected success\n", Tag, Err);
            if (Row == 3)
            {
                ok(NotFound(Dir), "G3 %s: the directory is still there while the stream is open\n", Tag);
                CloseHandle(H);
                ok(NotFound(Dir), "G3 %s: the directory is there after the stream closed\n", Tag);
            }
            else if (Row == 4)
            {
                HANDLE S;
                if (D != INVALID_HANDLE_VALUE)
                    CloseHandle(D);
                ok(Listed(Dir), "G3 %s: the directory is not listed after its handle closed\n", Tag);
                S = CreateFileW(Stream, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                                0, NULL);
                Err = GetLastError();
                ok(S == INVALID_HANDLE_VALUE && Err == ERROR_ACCESS_DENIED, "G3 %s: the open of the stream: error %lu, expected 5\n",
                   Tag, S == INVALID_HANDLE_VALUE ? Err : 0);
                if (S != INVALID_HANDLE_VALUE)
                    CloseHandle(S);
                CloseHandle(H);
                ok(NotFound(Dir), "G3 %s: the directory is there after the stream closed\n", Tag);
            }
            else if (Row == 5)
            {
                CloseHandle(H);
                if (D != INVALID_HANDLE_VALUE)
                    CloseHandle(D);
                ok(NotFound(Dir), "G3 %s: the directory is there after both handles closed\n", Tag);
            }
            else
            {
                CloseHandle(H);
                ok(NotFound(Dir) && Exists(Renamed), "G3 %s: the directory was not renamed\n", Tag);
            }
        }
        RemoveDirectoryW(Renamed);
        RemoveDirectoryW(Dir);
    }
}

/*
 * Windows Server 2022, measured: a file with two named streams s1 and s2, each with a read handle that shares delete.
 * DeleteFile succeeds at once; the file and both streams are then not found (error 2, not listed) while the handles are open;
 * a new file of the same name can be made with CREATE_NEW right after the delete or after the first stream handle closed.
 * Both close orders, each with no CREATE_NEW, CREATE_NEW after DeleteFile, CREATE_NEW after the first close.
 */
static VOID TestTwoStreamsDeleteFile(VOID)
{
    static const PCSTR VariantName[3] = { "no CREATE_NEW", "CREATE_NEW after DeleteFile", "CREATE_NEW after the first close" };
    WCHAR S1[MAX_PATH], S2[MAX_PATH];
    ULONG Order, Variant;

    for (Order = 0; Order < 2; Order++)
    {
        for (Variant = 0; Variant < 3; Variant++)
        {
            PCSTR O = Order ? "s2,s1" : "s1,s2", V = VariantName[Variant];
            HANDLE H1, H2, N, First, Second;
            DWORD Done;
            CHAR Byte;

            if (!MakeFileWithStream(L"delopen.txt"))
            {
                skip("G4 %s %s: cannot make the file\n", O, V);
                continue;
            }
            _snwprintf(S1, MAX_PATH - 1, L"%ls:s1", DoFile);
            S1[MAX_PATH - 1] = 0;
            _snwprintf(S2, MAX_PATH - 1, L"%ls:s2", DoFile);
            S2[MAX_PATH - 1] = 0;
            H1 = CreateFileW(S1, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
            H2 = CreateFileW(S2, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
            if (H1 != INVALID_HANDLE_VALUE)
            {
                WriteFile(H1, "1", 1, &Done, NULL);
                CloseHandle(H1);
            }
            if (H2 != INVALID_HANDLE_VALUE)
            {
                WriteFile(H2, "2", 1, &Done, NULL);
                CloseHandle(H2);
            }
            H1 = CreateFileW(S1, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
            H2 = CreateFileW(S2, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
            ok(H1 != INVALID_HANDLE_VALUE && H2 != INVALID_HANDLE_VALUE, "G4 %s %s: stream opens failed %lu\n", O, V, GetLastError());
            if (H1 == INVALID_HANDLE_VALUE || H2 == INVALID_HANDLE_VALUE)
            {
                if (H1 != INVALID_HANDLE_VALUE)
                    CloseHandle(H1);
                if (H2 != INVALID_HANDLE_VALUE)
                    CloseHandle(H2);
                DeleteFileW(DoFile);
                continue;
            }
            First = Order ? H2 : H1;
            Second = Order ? H1 : H2;
            ok(DeleteFileW(DoFile), "G4 %s %s: DeleteFile failed %lu\n", O, V, GetLastError());
            ok(NotFound(DoFile), "G4 %s %s: the file is still there after DeleteFile\n", O, V);
            ok(NotFound(S1) && NotFound(S2), "G4 %s %s: a stream is still there after DeleteFile\n", O, V);
            if (Variant == 1)
            {
                N = CreateFileW(DoFile, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
                ok(N != INVALID_HANDLE_VALUE, "G4 %s %s: CREATE_NEW failed %lu\n", O, V, GetLastError());
                if (N != INVALID_HANDLE_VALUE)
                    CloseHandle(N);
            }
            CloseHandle(First);
            if (Variant != 1)
                ok(NotFound(DoFile), "G4 %s %s: the file is there after the first close\n", O, V);
            /* the record lives on for the open handle */
            ok(ReadFile(Second, &Byte, 1, &Done, NULL) && Done == 1 && Byte == (Order ? '1' : '2'),
               "G4 %s %s: the open stream cannot be read %lu\n", O, V, GetLastError());
            if (Variant == 2)
            {
                N = CreateFileW(DoFile, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
                ok(N != INVALID_HANDLE_VALUE, "G4 %s %s: CREATE_NEW failed %lu\n", O, V, GetLastError());
                if (N != INVALID_HANDLE_VALUE)
                    CloseHandle(N);
            }
            CloseHandle(Second);
            if (Variant == 0)
                ok(NotFound(DoFile), "G4 %s %s: the file is there after the last close\n", O, V);
            else
                ok(Exists(DoFile) && NotFound(S1) && NotFound(S2), "G4 %s %s: the new file is not there, or has the old streams\n",
                   O, V);
            DeleteFileW(DoFile);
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
    TestNamesWithStreamWithoutShareDelete();
    TestDirectoryWithOpenStream();
    TestTwoStreamsDeleteFile();
    NtCleanup();
}
