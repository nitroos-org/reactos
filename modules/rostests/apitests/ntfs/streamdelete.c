/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NTFS: a delete that races the close of a named stream of the file removes the file
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define SD_ROUNDS 1500
#define SD_SHARE (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)
#define SD_BYTES 4096

/*
 * The delete is done by the last cleanup of the deleting handle.  The file's named stream has just been written; its handle is
 * being closed by another thread, and the close writes the stream's data to the disk (or the lazy writer does), which holds a
 * reference on the stream's record until the transfer ends.  A delete that the file system accepted must wait for that and
 * remove the file; one that is dropped leaves a file whose DeleteFile succeeded (on Windows no call fails and no file is left).
 */
typedef struct _SD_ROUND
{
    WCHAR File[MAX_PATH], Stream[MAX_PATH];
    HANDLE GoA, GoB, DoneA, DoneB;
    LONG Mode;
    LONG Quit;
    LONG WriteFailed, DeleteGaveUp, Calls, FirstFailed;
} SD_ROUND;

static SD_ROUND Sd;

static DWORD WINAPI StreamCloser(LPVOID Context)
{
    static CHAR Data[SD_BYTES];
    UNREFERENCED_PARAMETER(Context);
    memset(Data, 'a', sizeof(Data));
    for (;;)
    {
        DWORD Done = 0;
        HANDLE H;

        WaitForSingleObject(Sd.GoA, INFINITE);
        if (Sd.Quit)
            return 0;
        H = CreateFileW(Sd.Stream, GENERIC_READ | GENERIC_WRITE, SD_SHARE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (H == INVALID_HANDLE_VALUE)
        {
            InterlockedIncrement(&Sd.WriteFailed);
            SetEvent(Sd.GoB);
        }
        else
        {
            if (!WriteFile(H, Data, sizeof(Data), &Done, NULL) || Done != sizeof(Data))
                InterlockedIncrement(&Sd.WriteFailed);
            SetEvent(Sd.GoB);           /* the delete starts here, the close is next */
            CloseHandle(H);
        }
        SetEvent(Sd.DoneA);
    }
}

static BOOL TryDelete(VOID)
{
    FILE_DISPOSITION_INFORMATION Disp = { TRUE };
    IO_STATUS_BLOCK Iosb;
    HANDLE H;
    NTSTATUS Status;

    if (Sd.Mode == 0)
        return DeleteFileW(Sd.File);
    /* The same by hand: open for DELETE, set the disposition, close (the delete is done by the cleanup). */
    Status = NtOpen(Sd.File, DELETE, SD_SHARE, FILE_OPEN, FILE_OPEN_REPARSE_POINT, NULL, &H);
    if (!NT_SUCCESS(Status))
        return FALSE;
    Status = NtSetInformationFile(H, &Iosb, &Disp, sizeof(Disp), FileDispositionInformation);
    NtClose(H);
    return NT_SUCCESS(Status);
}

static DWORD WINAPI Deleter(LPVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    for (;;)
    {
        ULONG Tries = 0;

        WaitForSingleObject(Sd.GoB, INFINITE);
        if (Sd.Quit)
            return 0;
        for (;;)
        {
            InterlockedIncrement(&Sd.Calls);
            if (TryDelete())
                break;
            if (Tries++ == 0)
                InterlockedIncrement(&Sd.FirstFailed);
            if (GetFileAttributesW(Sd.File) == INVALID_FILE_ATTRIBUTES)
                break;                  /* gone */
            if (Tries > 100000)
            {
                InterlockedIncrement(&Sd.DeleteGaveUp);
                break;
            }
            if (Tries > 1000)
                Sleep(1);
        }
        SetEvent(Sd.DoneB);
    }
}

/* Runs the rounds of one delete mode; returns the files left after a delete that succeeded. */
static ULONG RunRounds(ULONG Mode, ULONG *Created)
{
    HANDLE Closer, Delete;
    ULONG i, Left = 0;
    WCHAR Name[32];

    Sd.Mode = Mode;
    Sd.Quit = 0;
    Sd.WriteFailed = Sd.DeleteGaveUp = Sd.Calls = Sd.FirstFailed = 0;
    *Created = 0;
    Closer = CreateThread(NULL, 0, StreamCloser, NULL, 0, NULL);
    Delete = CreateThread(NULL, 0, Deleter, NULL, 0, NULL);
    ok(Closer && Delete, "CreateThread failed: %lu\n", GetLastError());
    if (!Closer || !Delete)
        return 0;
    for (i = 0; i < SD_ROUNDS; i++)
    {
        HANDLE H;
        DWORD Done;

        _snwprintf(Name, 31, L"m%lu-%lu.tmp", Mode, i);
        NtPath(Sd.File, Name);
        _snwprintf(Sd.Stream, MAX_PATH - 1, L"%ls:s", Sd.File);
        H = CreateFileW(Sd.File, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (H == INVALID_HANDLE_VALUE)
            continue;
        WriteFile(H, "seed", 4, &Done, NULL);
        CloseHandle(H);
        H = CreateFileW(Sd.Stream, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (H == INVALID_HANDLE_VALUE)
        {
            DeleteFileW(Sd.File);
            continue;
        }
        WriteFile(H, "seed", 4, &Done, NULL);
        CloseHandle(H);
        (*Created)++;
        SetEvent(Sd.GoA);
        WaitForSingleObject(Sd.DoneA, INFINITE);
        WaitForSingleObject(Sd.DoneB, INFINITE);
        if (GetFileAttributesW(Sd.File) != INVALID_FILE_ATTRIBUTES)
        {
            Left++;
            DeleteFileW(Sd.File);       /* the next round does not meet it */
        }
    }
    Sd.Quit = 1;
    SetEvent(Sd.GoA);
    SetEvent(Sd.GoB);
    WaitForSingleObject(Closer, INFINITE);
    WaitForSingleObject(Delete, INFINITE);
    CloseHandle(Closer);
    CloseHandle(Delete);
    return Left;
}

START_TEST(NtfsDeleteStreamCloseRace)
{
    ULONG Mode, Created, Left;

    if (!NtInit("NtfsDeleteStreamCloseRace"))
        return;
    Sd.GoA = CreateEventW(NULL, FALSE, FALSE, NULL);
    Sd.GoB = CreateEventW(NULL, FALSE, FALSE, NULL);
    Sd.DoneA = CreateEventW(NULL, FALSE, FALSE, NULL);
    Sd.DoneB = CreateEventW(NULL, FALSE, FALSE, NULL);
    for (Mode = 0; Mode < 2; Mode++)
    {
        Left = RunRounds(Mode, &Created);
        trace("mode %lu: %lu rounds, %ld delete calls, %ld first calls failed, %lu files left\n", Mode, Created, Sd.Calls,
              Sd.FirstFailed, Left);
        ok(Created == SD_ROUNDS, "mode %lu: only %lu of %d files were created\n", Mode, Created, SD_ROUNDS);
        ok(Sd.WriteFailed == 0, "mode %lu: %ld writes to the stream failed\n", Mode, Sd.WriteFailed);
        ok(Sd.DeleteGaveUp == 0, "mode %lu: %ld deletes never succeeded\n", Mode, Sd.DeleteGaveUp);
        ok(Left == 0, "mode %lu: %lu of %lu files were left after DeleteFile succeeded\n", Mode, Left, Created);
    }
    CloseHandle(Sd.GoA);
    CloseHandle(Sd.GoB);
    CloseHandle(Sd.DoneA);
    CloseHandle(Sd.DoneB);
    NtCleanup();
}
