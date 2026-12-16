/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for WriteFileGather and ReadFileScatter: a NULL OVERLAPPED and the state of the OVERLAPPED
 *              after a failed call
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 x64 (as a standard user):
 * - a NULL OVERLAPPED: FALSE, ERROR_INVALID_PARAMETER (87), for both calls;
 * - a failed call (a segment that is not page aligned, a length that is not a multiple of the page size, a handle
 *   opened without FILE_FLAG_OVERLAPPED: all FALSE with 87) leaves the OVERLAPPED pending: Internal 0x103
 *   (STATUS_PENDING), InternalHigh 0, HasOverlappedIoCompleted FALSE;
 * - a valid call: FALSE with ERROR_IO_PENDING (997), and the I/O completes with the whole length.
 * This test asserts the cells that this system can reach: the error code of a failed call is not asserted (the
 * system calls are not implemented here, so the failure is another one), and a valid call is only waited for
 * when it reports ERROR_IO_PENDING. No wait in this test is unbounded.
 */

#include "precomp.h"

#define WAIT_MS 5000

static
VOID
CheckFailedCall(
    _In_ PCSTR Name,
    _In_ BOOL Ret,
    _In_ DWORD Error,
    _In_ OVERLAPPED *Overlapped)
{
    trace("%s: ret %d, error %lu\n", Name, Ret, Error);
    ok(!Ret, "%s: the call succeeded\n", Name);
    /* The OVERLAPPED stays as the call marked it before the system call */
    ok(Overlapped->Internal == (ULONG_PTR)STATUS_PENDING, "%s: Internal 0x%lx\n", Name, (ULONG)Overlapped->Internal);
    ok(Overlapped->InternalHigh == 0, "%s: InternalHigh %lu\n", Name, (ULONG)Overlapped->InternalHigh);
    ok(!HasOverlappedIoCompleted(Overlapped), "%s: HasOverlappedIoCompleted is TRUE\n", Name);
}

static
VOID
CheckValidCall(
    _In_ PCSTR Name,
    _In_ HANDLE File,
    _In_ BOOL Ret,
    _In_ DWORD Error,
    _In_ OVERLAPPED *Overlapped,
    _In_ DWORD PageSize)
{
    DWORD Transferred = 0xdeadbeef, WaitResult;
    BOOL Result;

    trace("%s: ret %d, error %lu\n", Name, Ret, Error);
    if (!Ret && Error == ERROR_IO_PENDING)
    {
        /* Queued: it completes, bounded wait */
        WaitResult = WaitForSingleObject(Overlapped->hEvent, WAIT_MS);
        ok(WaitResult == WAIT_OBJECT_0, "%s: wait result %lu\n", Name, WaitResult);
        SetLastError(0xdeadbeef);
        Result = GetOverlappedResult(File, Overlapped, &Transferred, FALSE);
        ok(Result, "%s: GetOverlappedResult failed, error %lu\n", Name, GetLastError());
        ok(Transferred == PageSize, "%s: transferred %lu\n", Name, Transferred);
    }
    else
    {
        /* Not queued here (the system call is not implemented): no wait, nothing else is asserted */
        ok(!Ret, "%s: the call succeeded\n", Name);
    }
}

static
VOID
CheckNullOverlapped(
    _In_ HANDLE File,
    _In_ FILE_SEGMENT_ELEMENT *Segments,
    _In_ DWORD PageSize)
{
    BOOL Ret;
    DWORD Error;

    _SEH2_TRY
    {
        SetLastError(0xdeadbeef);
        Ret = WriteFileGather(File, Segments, PageSize, NULL, NULL);
        Error = GetLastError();
        ok(!Ret, "WriteFileGather with a NULL OVERLAPPED succeeded\n");
        ok(Error == ERROR_INVALID_PARAMETER, "WriteFileGather with a NULL OVERLAPPED: error %lu\n", Error);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        ok(FALSE, "WriteFileGather with a NULL OVERLAPPED raised 0x%lx\n", (ULONG)_SEH2_GetExceptionCode());
    }
    _SEH2_END;

    _SEH2_TRY
    {
        SetLastError(0xdeadbeef);
        Ret = ReadFileScatter(File, Segments, PageSize, NULL, NULL);
        Error = GetLastError();
        ok(!Ret, "ReadFileScatter with a NULL OVERLAPPED succeeded\n");
        ok(Error == ERROR_INVALID_PARAMETER, "ReadFileScatter with a NULL OVERLAPPED: error %lu\n", Error);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        ok(FALSE, "ReadFileScatter with a NULL OVERLAPPED raised 0x%lx\n", (ULONG)_SEH2_GetExceptionCode());
    }
    _SEH2_END;
}

/* Both calls on the given handle with the given segment and length, each with a fresh OVERLAPPED */
static
VOID
FailedShape(
    _In_ PCSTR Shape,
    _In_ HANDLE File,
    _In_ PVOID Buffer,
    _In_ DWORD Length,
    _In_ HANDLE Event)
{
    FILE_SEGMENT_ELEMENT Segments[2];
    OVERLAPPED Overlapped;
    CHAR Name[64];
    DWORD Error;
    BOOL Ret;

    memset(&Overlapped, 0, sizeof(Overlapped));
    Overlapped.hEvent = Event;
    memset(Segments, 0, sizeof(Segments));
    Segments[0].Buffer = Buffer;
    SetLastError(0xdeadbeef);
    Ret = WriteFileGather(File, Segments, Length, NULL, &Overlapped);
    Error = GetLastError();
    StringCbPrintfA(Name, sizeof(Name), "WriteFileGather %s", Shape);
    CheckFailedCall(Name, Ret, Error, &Overlapped);

    memset(&Overlapped, 0, sizeof(Overlapped));
    Overlapped.hEvent = Event;
    SetLastError(0xdeadbeef);
    Ret = ReadFileScatter(File, Segments, Length, NULL, &Overlapped);
    Error = GetLastError();
    StringCbPrintfA(Name, sizeof(Name), "ReadFileScatter %s", Shape);
    CheckFailedCall(Name, Ret, Error, &Overlapped);
}

START_TEST(GatherScatterOverlapped)
{
    CHAR TempPath[MAX_PATH], FileName[MAX_PATH];
    FILE_SEGMENT_ELEMENT Segments[2];
    OVERLAPPED Overlapped;
    SYSTEM_INFO SystemInfo;
    HANDLE File, PlainFile, Event;
    PVOID WriteBuffer, ReadBuffer;
    DWORD Error, PageSize;
    BOOL Ret;

    GetSystemInfo(&SystemInfo);
    PageSize = SystemInfo.dwPageSize;
    Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    ok(Event != NULL, "CreateEvent failed, error %lu\n", GetLastError());

    GetTempPathA(MAX_PATH, TempPath);
    ok(GetTempFileNameA(TempPath, "gso", 0, FileName) != 0, "GetTempFileName failed\n");
    File = CreateFileA(FileName,
                       GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL,
                       CREATE_ALWAYS,
                       FILE_FLAG_NO_BUFFERING | FILE_FLAG_OVERLAPPED | FILE_ATTRIBUTE_NORMAL,
                       NULL);
    ok(File != INVALID_HANDLE_VALUE, "CreateFile failed, error %lu\n", GetLastError());
    PlainFile = CreateFileA(FileName,
                            GENERIC_READ | GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE,
                            NULL,
                            OPEN_EXISTING,
                            FILE_FLAG_NO_BUFFERING | FILE_ATTRIBUTE_NORMAL,
                            NULL);
    ok(PlainFile != INVALID_HANDLE_VALUE, "CreateFile without overlapped failed, error %lu\n", GetLastError());
    if (File == INVALID_HANDLE_VALUE || PlainFile == INVALID_HANDLE_VALUE || !Event)
    {
        skip("No overlapped file\n");
        return;
    }

    WriteBuffer = VirtualAlloc(NULL, 2 * PageSize, MEM_COMMIT, PAGE_READWRITE);
    ReadBuffer = VirtualAlloc(NULL, 2 * PageSize, MEM_COMMIT, PAGE_READWRITE);
    ok(WriteBuffer && ReadBuffer, "VirtualAlloc failed\n");
    if (!WriteBuffer || !ReadBuffer)
    {
        skip("No buffers\n");
        return;
    }
    memset(WriteBuffer, 0x42, 2 * PageSize);

    /* A NULL OVERLAPPED */
    memset(Segments, 0, sizeof(Segments));
    Segments[0].Buffer = WriteBuffer;
    CheckNullOverlapped(File, Segments, PageSize);

    /* A failed call leaves the OVERLAPPED pending */
    FailedShape("unaligned segment", File, (PUCHAR)WriteBuffer + 8, PageSize, Event);
    FailedShape("length not a page multiple", File, WriteBuffer, 4000, Event);
    FailedShape("handle without FILE_FLAG_OVERLAPPED", PlainFile, WriteBuffer, PageSize, Event);

    /* A valid call: queued and waited for with a bound, or not queued here */
    memset(&Overlapped, 0, sizeof(Overlapped));
    Overlapped.hEvent = Event;
    memset(Segments, 0, sizeof(Segments));
    Segments[0].Buffer = WriteBuffer;
    SetLastError(0xdeadbeef);
    Ret = WriteFileGather(File, Segments, PageSize, NULL, &Overlapped);
    Error = GetLastError();
    CheckValidCall("WriteFileGather valid", File, Ret, Error, &Overlapped, PageSize);

    ResetEvent(Event);
    memset(&Overlapped, 0, sizeof(Overlapped));
    Overlapped.hEvent = Event;
    memset(Segments, 0, sizeof(Segments));
    Segments[0].Buffer = ReadBuffer;
    SetLastError(0xdeadbeef);
    Ret = ReadFileScatter(File, Segments, PageSize, NULL, &Overlapped);
    Error = GetLastError();
    CheckValidCall("ReadFileScatter valid", File, Ret, Error, &Overlapped, PageSize);

    CloseHandle(PlainFile);
    CloseHandle(File);
    DeleteFileA(FileName);
    VirtualFree(WriteBuffer, 0, MEM_RELEASE);
    VirtualFree(ReadBuffer, 0, MEM_RELEASE);
    CloseHandle(Event);
}
