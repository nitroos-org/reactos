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

START_TEST(NtfsDeleteOpenStream)
{
    if (!NtInit("NtfsDeleteOpenStream"))
        return;
    TestStreamWithoutShareDelete();
    NtCleanup();
}
