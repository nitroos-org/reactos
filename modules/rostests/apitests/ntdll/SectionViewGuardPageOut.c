/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Guard and no-access pages of file views while memory is short: the page-out takes them like any page,
 *              and their content and protection are what they were
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <pseh/pseh2.h>

#define VIEW_PAGES      32
#define GUARD_LOOP_PAGE 5   /* re-armed and touched by two threads */
#define COPY_PAGE       3   /* private copy in the copy view, no access while memory is short */
#define NOACCESS_PAGE   10  /* no access while memory is short */
#define GUARD_PAGE      12  /* guard while memory is short, not touched */
#define CONTROL_PAGE    20  /* of the copy view: never touched before the fault count control */
#define PRESSURE_SECONDS 12
#define ROUNDS          3

static volatile LONG g_Stop;
static ULONG g_OutNoAccess, g_OutCopy;   /* rounds in which the page was found paged out */

/* The page fault count of this process (VM_COUNTERS.PageFaultCount) */
static ULONG FaultCount(void)
{
    VM_COUNTERS Counters;

    if (!NT_SUCCESS(NtQueryInformationProcess(NtCurrentProcess(), ProcessVmCounters, &Counters, sizeof(Counters), NULL)))
        return 0;
    return Counters.PageFaultCount;
}

/*
 * Read one byte of a page that was made readable again, and say whether the read faulted. A page still in memory got a
 * valid entry back from the protection change and does not fault; a page the page-out took faults to be read in.
 * Only this thread runs now (the workers have finished), so the count changes only by this read.
 */
static BOOLEAN ReadFaults(PUCHAR Page)
{
    ULONG Before = FaultCount();

    (void)*(volatile UCHAR *)(Page + 128);
    return FaultCount() != Before;
}

typedef struct _WORKER
{
    PUCHAR View;
    ULONG Mode;     /* 1 write, 2 guard */
    LONG Rounds;
} WORKER;

static DWORD WINAPI WorkerThread(PVOID Param)
{
    WORKER *W = Param;
    ULONG Old, Seed = (ULONG)(ULONG_PTR)W ^ GetCurrentThreadId();
    ULONG Spin = 0;

    while (!g_Stop)
    {
        Seed = Seed * 1103515245 + 12345;
        if (W->Mode == 1)
        {
            ULONG Page = (Seed >> 16) % VIEW_PAGES;
            if (Page != NOACCESS_PAGE && Page != GUARD_PAGE)
            {
                _SEH2_TRY
                {
                    W->View[Page * PAGE_SIZE + 8] = (UCHAR)Seed;
                }
                _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                {
                    /* the guard page of the other threads */
                }
                _SEH2_END;
            }
        }
        else
        {
            PUCHAR Page = W->View + GUARD_LOOP_PAGE * PAGE_SIZE;
            VirtualProtect(Page, PAGE_SIZE, PAGE_READWRITE | PAGE_GUARD, &Old);
            _SEH2_TRY
            {
                Page[0] = 1;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
            }
            _SEH2_END;
        }
        if ((++Spin & 63) == 0)
            SwitchToThread();
        InterlockedIncrement(&W->Rounds);
    }
    return 0;
}

/* Commits and keeps touching about the physical memory and some more, so that the balancer pages out user pages */
static DWORD WINAPI PressureThread(PVOID Param)
{
    MEMORYSTATUSEX Ms;
    PUCHAR Chunks[128];
    ULONG Count = 0, i;
    SIZE_T Offset, ChunkSize = 32 * 1024 * 1024;
    ULONGLONG Wanted;

    UNREFERENCED_PARAMETER(Param);
    Ms.dwLength = sizeof(Ms);
    GlobalMemoryStatusEx(&Ms);
    Wanted = min(Ms.ullTotalPhys + (128ULL << 20), Ms.ullAvailPageFile / 2);
    while (Count < _countof(Chunks) && (ULONGLONG)Count * ChunkSize < Wanted && !g_Stop)
    {
        Chunks[Count] = VirtualAlloc(NULL, ChunkSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!Chunks[Count])
            break;
        Count++;
    }
    trace("pressure: %lu MB of %I64u MB physical\n", (ULONG)(Count * (ChunkSize >> 20)), Ms.ullTotalPhys >> 20);
    while (!g_Stop)
    {
        for (i = 0; i < Count && !g_Stop; i++)
        {
            for (Offset = 0; Offset < ChunkSize && !g_Stop; Offset += PAGE_SIZE)
                Chunks[i][Offset]++;
        }
    }
    for (i = 0; i < Count; i++)
        VirtualFree(Chunks[i], 0, MEM_RELEASE);
    return 0;
}

static void FillPage(PUCHAR Page, UCHAR Value)
{
    ULONG i;
    for (i = 64; i < PAGE_SIZE; i++)
        Page[i] = (UCHAR)(Value + i);
}

static BOOLEAN PageHas(PUCHAR Page, UCHAR Value)
{
    ULONG i;
    for (i = 64; i < PAGE_SIZE; i++)
    {
        if (Page[i] != (UCHAR)(Value + i))
            return FALSE;
    }
    return TRUE;
}

static void RunRound(ULONG Round)
{
    WCHAR Path[MAX_PATH], Name[MAX_PATH];
    HANDLE File, Mapping, Thread[4];
    PUCHAR View, Copy;
    WORKER W[3];
    MEMORY_BASIC_INFORMATION Mbi;
    ULONG Old, i;
    NTSTATUS Status;
    BOOLEAN OutNoAccess, OutCopy;

    GetTempPathW(_countof(Path), Path);
    GetTempFileNameW(Path, L"sgp", 0, Name);
    File = CreateFileW(Name, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    ok(File != INVALID_HANDLE_VALUE, "round %lu: CreateFile failed %lu\n", Round, GetLastError());
    if (File == INVALID_HANDLE_VALUE)
        return;
    SetFilePointer(File, VIEW_PAGES * PAGE_SIZE, NULL, FILE_BEGIN);
    SetEndOfFile(File);
    Mapping = CreateFileMappingW(File, NULL, PAGE_READWRITE, 0, VIEW_PAGES * PAGE_SIZE, NULL);
    ok(Mapping != NULL, "round %lu: CreateFileMapping failed %lu\n", Round, GetLastError());
    if (!Mapping)
    {
        CloseHandle(File);
        return;
    }
    View = MapViewOfFile(Mapping, FILE_MAP_WRITE, 0, 0, 0);
    Copy = MapViewOfFile(Mapping, FILE_MAP_COPY, 0, 0, 0);
    ok(View != NULL && Copy != NULL, "round %lu: MapViewOfFile failed %lu\n", Round, GetLastError());
    if (!View || !Copy)
    {
        if (View) UnmapViewOfFile(View);
        if (Copy) UnmapViewOfFile(Copy);
        CloseHandle(Mapping);
        CloseHandle(File);
        return;
    }

    /* The pages to keep: written, then protected */
    FillPage(View + NOACCESS_PAGE * PAGE_SIZE, 0x31);
    FillPage(View + GUARD_PAGE * PAGE_SIZE, 0x47);
    FillPage(View + COPY_PAGE * PAGE_SIZE, 0x11);
    FillPage(Copy + COPY_PAGE * PAGE_SIZE, 0x5a);    /* the private copy */
    ok(VirtualProtect(View + NOACCESS_PAGE * PAGE_SIZE, PAGE_SIZE, PAGE_NOACCESS, &Old), "round %lu: no access failed\n", Round);
    ok(VirtualProtect(View + GUARD_PAGE * PAGE_SIZE, PAGE_SIZE, PAGE_READWRITE | PAGE_GUARD, &Old), "round %lu: guard failed\n", Round);
    ok(VirtualProtect(Copy + COPY_PAGE * PAGE_SIZE, PAGE_SIZE, PAGE_NOACCESS, &Old), "round %lu: copy no access failed\n", Round);

    RtlZeroMemory(W, sizeof(W));
    for (i = 0; i < 3; i++)
        W[i].View = View;
    W[0].Mode = W[1].Mode = 2;
    W[2].Mode = 1;

    g_Stop = 0;
    for (i = 0; i < 3; i++)
        Thread[i] = CreateThread(NULL, 0, WorkerThread, &W[i], 0, NULL);
    Thread[3] = CreateThread(NULL, 0, PressureThread, NULL, 0, NULL);
    Sleep(PRESSURE_SECONDS * 1000);
    g_Stop = 1;
    for (i = 0; i < 4; i++)
    {
        if (Thread[i])
        {
            ok(WaitForSingleObject(Thread[i], 30000) == WAIT_OBJECT_0, "round %lu: thread %lu did not finish\n", Round, i);
            CloseHandle(Thread[i]);
        }
    }
    trace("round %lu: rounds %ld %ld %ld\n", Round, W[0].Rounds, W[1].Rounds, W[2].Rounds);

    /* Protection kept */
    ok(VirtualQuery(View + NOACCESS_PAGE * PAGE_SIZE, &Mbi, sizeof(Mbi)) == sizeof(Mbi) && Mbi.Protect == PAGE_NOACCESS,
       "round %lu: no-access page has protection 0x%lx\n", Round, Mbi.Protect);
    ok(VirtualQuery(View + GUARD_PAGE * PAGE_SIZE, &Mbi, sizeof(Mbi)) == sizeof(Mbi) && Mbi.Protect == (PAGE_READWRITE | PAGE_GUARD),
       "round %lu: guard page has protection 0x%lx\n", Round, Mbi.Protect);
    ok(VirtualQuery(Copy + COPY_PAGE * PAGE_SIZE, &Mbi, sizeof(Mbi)) == sizeof(Mbi) && Mbi.Protect == PAGE_NOACCESS,
       "round %lu: copy page has protection 0x%lx\n", Round, Mbi.Protect);

    /*
     * The guard page is still protected: its first touch raises STATUS_GUARD_PAGE_VIOLATION, whether it is in memory
     * or was paged out (Windows 10, measured for a file view: U7)
     */
    Status = STATUS_SUCCESS;
    _SEH2_TRY
    {
        (void)*(volatile UCHAR *)(View + GUARD_PAGE * PAGE_SIZE + 64);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    ok(Status == STATUS_GUARD_PAGE_VIOLATION, "round %lu: guard page access gave 0x%lx\n", Round, Status);

    /* Content kept: every page made readable first */
    ok(VirtualProtect(View + NOACCESS_PAGE * PAGE_SIZE, PAGE_SIZE, PAGE_READWRITE, &Old), "round %lu: restore failed\n", Round);
    ok(VirtualProtect(View + GUARD_PAGE * PAGE_SIZE, PAGE_SIZE, PAGE_READWRITE, &Old), "round %lu: guard restore failed\n", Round);
    ok(VirtualProtect(Copy + COPY_PAGE * PAGE_SIZE, PAGE_SIZE, PAGE_READONLY, &Old), "round %lu: copy restore failed %lu\n",
       Round, GetLastError());
    if (!VirtualQuery(View + NOACCESS_PAGE * PAGE_SIZE, &Mbi, sizeof(Mbi)) || Mbi.Protect != PAGE_READWRITE ||
        !VirtualQuery(View + GUARD_PAGE * PAGE_SIZE, &Mbi, sizeof(Mbi)) || Mbi.Protect != PAGE_READWRITE ||
        !VirtualQuery(Copy + COPY_PAGE * PAGE_SIZE, &Mbi, sizeof(Mbi)) || !(Mbi.Protect & (PAGE_READONLY | PAGE_READWRITE)))
    {
        skip("round %lu: pages not readable, content not checked\n", Round);
        UnmapViewOfFile(Copy);
        UnmapViewOfFile(View);
        CloseHandle(Mapping);
        CloseHandle(File);
        return;
    }
    /*
     * Was the page paged out? The content checks below show the read-back only for a page that was: the first read of
     * the no-access page and of the private copy faults if the page-out took it
     */
    /* Control of the method: the first read of a page of the copy view that nothing touched faults */
    ok(ReadFaults(Copy + CONTROL_PAGE * PAGE_SIZE), "round %lu: the first read of an untouched page did not fault\n", Round);
    OutNoAccess = ReadFaults(View + NOACCESS_PAGE * PAGE_SIZE);
    OutCopy = ReadFaults(Copy + COPY_PAGE * PAGE_SIZE);
    trace("round %lu: no-access page %s, private copy %s\n", Round, OutNoAccess ? "paged out" : "in memory",
          OutCopy ? "paged out" : "in memory");
    g_OutNoAccess += OutNoAccess;
    g_OutCopy += OutCopy;

    ok(PageHas(View + NOACCESS_PAGE * PAGE_SIZE, 0x31), "round %lu: no-access page lost its content\n", Round);
    ok(PageHas(View + GUARD_PAGE * PAGE_SIZE, 0x47), "round %lu: guard page lost its content\n", Round);
    ok(PageHas(Copy + COPY_PAGE * PAGE_SIZE, 0x5a), "round %lu: private copy lost its content\n", Round);
    ok(PageHas(View + COPY_PAGE * PAGE_SIZE, 0x11), "round %lu: the private copy reached the file view\n", Round);

    ok(UnmapViewOfFile(Copy), "round %lu: unmap copy failed %lu\n", Round, GetLastError());
    ok(UnmapViewOfFile(View), "round %lu: unmap failed %lu\n", Round, GetLastError());
    CloseHandle(Mapping);
    CloseHandle(File);
}

START_TEST(SectionViewGuardPageOut)
{
    ULONG Round;

    for (Round = 0; Round < ROUNDS; Round++)
        RunRound(Round);

    /* A soft check: the content checks proved the read-back only in the rounds counted here */
    trace("paged out in %lu of %u rounds: no-access page; %lu of %u: private copy\n", g_OutNoAccess, ROUNDS,
          g_OutCopy, ROUNDS);
    if (g_OutNoAccess == 0 || g_OutCopy == 0)
        skip("the page-out did not take the no-access page or the private copy in any round: their read-back was not shown\n");
}
