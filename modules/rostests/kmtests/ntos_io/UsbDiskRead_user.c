/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Kernel-Mode Test Suite for reads from a USB disk: every read completes
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * Needs a removable disk (the test skips without one) and writes nothing to it. It reads the first 16 MiB over
 * and over, uncached, in three sizes, one request at a time, so that every command of the disk is queued from the
 * completion of the one before it.
 */

#include <kmt_test.h>

#define READS       8000
#define SPAN        (16 * 1024 * 1024)
#define STEP        65536
#define WAIT_MS     15000

static
HANDLE
OpenRemovableDisk(VOID)
{
    char Root[] = "?:\\", Path[] = "\\\\.\\?:";
    char Letter;
    HANDLE Disk;

    for (Letter = 'C'; Letter <= 'Z'; Letter++)
    {
        Root[0] = Letter;
        if (GetDriveTypeA(Root) != DRIVE_REMOVABLE)
            continue;
        Path[4] = Letter;
        Disk = CreateFileA(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_FLAG_NO_BUFFERING | FILE_FLAG_OVERLAPPED, NULL);
        if (Disk != INVALID_HANDLE_VALUE)
            return Disk;
    }
    return INVALID_HANDLE_VALUE;
}

START_TEST(UsbDiskRead)
{
    static const DWORD Sizes[] = { 512, 4096, 65536 };
    HANDLE Disk, Event;
    PVOID Buffer;
    static OVERLAPPED Overlapped;   /* a request that never completes may still be written after the test */
    DWORD Size, Done, Error, Start, i, s;
    BOOL Success;

    Disk = OpenRemovableDisk();
    if (Disk == INVALID_HANDLE_VALUE)
    {
        skip(FALSE, "No removable disk\n");
        return;
    }
    Buffer = VirtualAlloc(NULL, STEP, MEM_COMMIT, PAGE_READWRITE);
    Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    ok(Buffer != NULL && Event != NULL, "Allocation failed, error %lu\n", GetLastError());
    if (!Buffer || !Event)
        goto Cleanup;

    /* a disk with less than SPAN bytes, or without medium, is not one to test with */
    ZeroMemory(&Overlapped, sizeof(Overlapped));
    Overlapped.hEvent = Event;
    Overlapped.Offset = SPAN - STEP;
    Success = ReadFile(Disk, Buffer, STEP, NULL, &Overlapped);
    if (!Success && GetLastError() != ERROR_IO_PENDING)
    {
        skip(FALSE, "The removable disk cannot be read, error %lu\n", GetLastError());
        goto Cleanup;
    }
    Error = WaitForSingleObject(Event, WAIT_MS);
    ok(Error == WAIT_OBJECT_0, "The first read did not complete\n");
    if (Error != WAIT_OBJECT_0)
        goto Abandon;
    if (!GetOverlappedResult(Disk, &Overlapped, &Done, FALSE) || Done != STEP)
    {
        skip(FALSE, "The removable disk is too small\n");
        goto Cleanup;
    }

    for (s = 0; s < ARRAYSIZE(Sizes); s++)
    {
        Size = Sizes[s];
        Start = GetTickCount();
        for (i = 0; i < READS; i++)
        {
            ZeroMemory(&Overlapped, sizeof(Overlapped));
            Overlapped.hEvent = Event;
            Overlapped.Offset = (i % (SPAN / STEP)) * STEP;
            Success = ReadFile(Disk, Buffer, Size, NULL, &Overlapped);
            Error = GetLastError();
            if (!Success && Error != ERROR_IO_PENDING)
            {
                ok(FALSE, "Read %lu of %lu bytes failed, error %lu\n", i, Size, Error);
                goto Cleanup;
            }
            Error = WaitForSingleObject(Event, WAIT_MS);
            ok(Error == WAIT_OBJECT_0, "Read %lu of %lu bytes did not complete\n", i, Size);
            if (Error != WAIT_OBJECT_0)
                goto Abandon;
            Success = GetOverlappedResult(Disk, &Overlapped, &Done, FALSE);
            if (!Success || Done != Size)
            {
                ok(FALSE, "Read %lu of %lu bytes returned %lu, error %lu\n", i, Size, Done, GetLastError());
                goto Cleanup;
            }
        }
        trace("%u reads of %lu bytes in %lu ms\n", READS, Size, GetTickCount() - Start);
    }
    ok(TRUE, "All reads completed\n");

Cleanup:
    if (Event)
        CloseHandle(Event);
    if (Buffer)
        VirtualFree(Buffer, 0, MEM_RELEASE);
    CloseHandle(Disk);
    return;

Abandon:
    /* The request is still pending: its buffer, event and OVERLAPPED are left to the end of the process */
    CancelIo(Disk);
}
