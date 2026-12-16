/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Data written through a file view while another thread changes the protection of its pages reaches
 *              the file on FlushViewOfFile
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A thread writes increasing numbers to the first ULONG of every page of a file view, while the main thread changes
 * the protection of the pages between PAGE_READWRITE and PAGE_EXECUTE_READWRITE (both writable, so the writer never
 * faults), and a third thread flushes the view over and over, so that the pages are marked dirty again while their
 * protection changes. After each round the threads stop, FlushViewOfFile writes the range, and a non-cached read through a
 * second handle (FILE_FLAG_NO_BUFFERING: from the disk) must return the last number written to every page. A
 * protection change keeps the page's dirty state, so the flush writes every page written before or during it.
 */

#include "precomp.h"

#define PAGES       16
#define ROUNDS      4
#define ROUND_MS    750

static PULONG Pages[PAGES];
static ULONG Last[PAGES];
static volatile LONG Stop;
/* Not reset between rounds, so that a value left from an earlier round never matches */
static ULONG Seq = 1;

static DWORD WINAPI Writer(PVOID Parameter)
{
    ULONG i;

    UNREFERENCED_PARAMETER(Parameter);
    while (!Stop)
    {
        for (i = 0; i < PAGES; i++)
        {
            *(volatile ULONG *)Pages[i] = Seq;
            Last[i] = Seq++;
        }
    }
    return 0;
}

/* Flushes the view over and over: each flush takes the dirty state of the pages, so that the next write marks a page
   dirty again, possibly while its protection is being changed */
static DWORD WINAPI Flusher(PVOID Parameter)
{
    ULONG Flushes = 0;

    UNREFERENCED_PARAMETER(Parameter);
    while (!Stop)
    {
        if (FlushViewOfFile(Pages[0], PAGES * PAGE_SIZE))
            Flushes++;
    }
    return Flushes;
}

START_TEST(ProtectViewDirtyFlush)
{
    WCHAR Dir[MAX_PATH], Path[MAX_PATH];
    HANDLE File, Mapping, Reader, Thread, FlushThread;
    PBYTE View, Buffer;
    DWORD Written, Read, Old, Start, Flushes;
    ULONG Round, i, Changes, Bad;
    LARGE_INTEGER Position;

    GetTempPathW(_countof(Dir), Dir);
    GetTempFileNameW(Dir, L"pvd", 0, Path);
    File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                       CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(File != INVALID_HANDLE_VALUE, "CreateFile failed, error %lu\n", GetLastError());
    if (File == INVALID_HANDLE_VALUE)
        return;

    Buffer = VirtualAlloc(NULL, PAGES * PAGE_SIZE, MEM_COMMIT, PAGE_READWRITE);
    ok(Buffer != NULL, "VirtualAlloc failed\n");
    if (!Buffer)
        goto CloseFile;
    ok(WriteFile(File, Buffer, PAGES * PAGE_SIZE, &Written, NULL) && Written == PAGES * PAGE_SIZE,
       "WriteFile failed, error %lu\n", GetLastError());
    ok(FlushFileBuffers(File), "FlushFileBuffers failed, error %lu\n", GetLastError());

    Mapping = CreateFileMappingW(File, NULL, PAGE_EXECUTE_READWRITE, 0, 0, NULL);
    ok(Mapping != NULL, "CreateFileMapping failed, error %lu\n", GetLastError());
    if (!Mapping)
        goto FreeBuffer;
    View = MapViewOfFile(Mapping, FILE_MAP_ALL_ACCESS | FILE_MAP_EXECUTE, 0, 0, 0);
    ok(View != NULL, "MapViewOfFile failed, error %lu\n", GetLastError());
    if (!View)
        goto CloseMapping;
    for (i = 0; i < PAGES; i++)
        Pages[i] = (PULONG)(View + i * PAGE_SIZE);

    for (Round = 0; Round < ROUNDS; Round++)
    {
        Stop = 0;
        Thread = CreateThread(NULL, 0, Writer, NULL, 0, NULL);
        ok(Thread != NULL, "CreateThread failed, error %lu\n", GetLastError());
        if (!Thread)
            break;
        FlushThread = CreateThread(NULL, 0, Flusher, NULL, 0, NULL);
        ok(FlushThread != NULL, "CreateThread failed, error %lu\n", GetLastError());

        Changes = 0;
        Start = GetTickCount();
        while (GetTickCount() - Start < ROUND_MS)
        {
            for (i = 0; i < PAGES; i++)
            {
                if (VirtualProtect(Pages[i], PAGE_SIZE, (Changes & 1) ? PAGE_READWRITE : PAGE_EXECUTE_READWRITE, &Old))
                    Changes++;
            }
        }
        InterlockedExchange(&Stop, 1);
        WaitForSingleObject(Thread, INFINITE);
        CloseHandle(Thread);
        Flushes = 0;
        if (FlushThread)
        {
            WaitForSingleObject(FlushThread, INFINITE);
            GetExitCodeThread(FlushThread, &Flushes);
            CloseHandle(FlushThread);
        }
        ok(Changes != 0, "round %lu: no protection change was taken\n", Round);
        trace("round %lu: %lu protection changes, %lu flushes\n", Round, Changes, Flushes);
        VirtualProtect(View, PAGES * PAGE_SIZE, PAGE_READWRITE, &Old);

        ok(FlushViewOfFile(View, PAGES * PAGE_SIZE), "round %lu: FlushViewOfFile failed, error %lu\n", Round,
           GetLastError());

        Reader = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                             FILE_FLAG_NO_BUFFERING, NULL);
        ok(Reader != INVALID_HANDLE_VALUE, "non-cached open failed, error %lu\n", GetLastError());
        if (Reader == INVALID_HANDLE_VALUE)
            break;
        Position.QuadPart = 0;
        SetFilePointerEx(Reader, Position, NULL, FILE_BEGIN);
        ok(ReadFile(Reader, Buffer, PAGES * PAGE_SIZE, &Read, NULL) && Read == PAGES * PAGE_SIZE,
           "non-cached read failed, error %lu, %lu bytes\n", GetLastError(), Read);
        CloseHandle(Reader);

        Bad = 0;
        for (i = 0; i < PAGES; i++)
        {
            if (*(PULONG)(Buffer + i * PAGE_SIZE) != Last[i])
            {
                if (Bad++ == 0)
                    trace("round %lu page %lu: the file holds %lu, the last write was %lu\n", Round, i,
                          *(PULONG)(Buffer + i * PAGE_SIZE), Last[i]);
            }
        }
        ok(Bad == 0, "round %lu: %lu of %u pages lost their last write (%lu protection changes)\n", Round, Bad,
           PAGES, Changes);
    }

    UnmapViewOfFile(View);
CloseMapping:
    CloseHandle(Mapping);
FreeBuffer:
    VirtualFree(Buffer, 0, MEM_RELEASE);
CloseFile:
    CloseHandle(File);
    DeleteFileW(Path);
}
