/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for MEM_WRITE_WATCH, GetWriteWatch and ResetWriteWatch under concurrency
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A write to a watched page must be reported by the next GetWriteWatch, whatever else the process does at the
 * same time: other threads reading the page while it is being mapped, the page being trimmed and mapped again,
 * VirtualProtect, a reset racing with an I/O into the buffer, a part of the region being released.
 */

#include "precomp.h"

#include <ndk/mmfuncs.h>
#include <ndk/psfuncs.h>
#include <pseh/pseh2.h>

#define PG 4096

static ULONG_PTR
WatchedPages(PVOID Base, SIZE_T Size, DWORD Flags, PVOID *Pages, ULONG_PTR Capacity)
{
    ULONG_PTR Count = Capacity;
    ULONG Granularity = 0;

    if (GetWriteWatch(Flags, Base, Size, Pages, &Count, &Granularity) != 0)
        return (ULONG_PTR)-1;
    return Count;
}

static BOOL
Reported(PVOID *Pages, ULONG_PTR Count, PVOID Page)
{
    ULONG_PTR i;

    for (i = 0; i < Count; i++)
        if (Pages[i] == Page) return TRUE;
    return FALSE;
}

/* --- readers and writers on pages that are not present yet ------------------------------------------------------ */

#define RACE_PAGES 64
static PUCHAR RaceBase;
static volatile LONG RaceStop;
static volatile UCHAR RaceWritten[RACE_PAGES];
/* Round n starts with RaceStart[n % 2]: a thread done with a round waits on the other event, which the main thread
   reset before it started this round, so no thread can run a round twice */
static HANDLE RaceStart[2], RaceDone;
static volatile LONG RaceRemaining;

static DWORD WINAPI
RaceThread(PVOID Param)
{
    BOOL Writer = (ULONG_PTR)Param & 1;
    ULONG Slot = (ULONG)(ULONG_PTR)Param;
    volatile ULONG Sink = 0;
    ULONG Round = 0;
    LONG i;

    for (;; Round++)
    {
        WaitForSingleObject(RaceStart[Round % 2], INFINITE);
        if (RaceStop) return 0;
        for (i = 0; i < RACE_PAGES; i++)
        {
            volatile ULONG *p = (volatile ULONG *)(RaceBase + i * PG) + Slot * 16;
            if (Writer)
            {
                *p = i + 1;
                RaceWritten[i] = 1;
            }
            else
            {
                Sink += *p;
            }
        }
        if (InterlockedDecrement(&RaceRemaining) == 0) SetEvent(RaceDone);
    }
}

static void
TestFirstTouchRace(void)
{
    PVOID Pages[RACE_PAGES];
    HANDLE Threads[4];
    ULONG_PTR Count, i, Missed = 0, Rounds = 0;
    DWORD End = GetTickCount() + 3000;
    SYSTEM_INFO Info;

    GetSystemInfo(&Info);
    if (Info.dwNumberOfProcessors < 2)
    {
        skip("one processor: no race to test\n");
        return;
    }

    RaceBase = VirtualAlloc(NULL, RACE_PAGES * PG, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE);
    ok(RaceBase != NULL, "VirtualAlloc failed: %lu\n", GetLastError());
    if (!RaceBase) return;

    RaceStart[0] = CreateEventW(NULL, TRUE, FALSE, NULL);
    RaceStart[1] = CreateEventW(NULL, TRUE, FALSE, NULL);
    RaceDone = CreateEventW(NULL, FALSE, FALSE, NULL);
    for (i = 0; i < 4; i++) Threads[i] = CreateThread(NULL, 0, RaceThread, (PVOID)(i + 1), 0, NULL);

    while (GetTickCount() < End)
    {
        /* Every page not present: the readers and the writers fault on the same pages at once */
        VirtualFree(RaceBase, RACE_PAGES * PG, MEM_DECOMMIT);
        VirtualAlloc(RaceBase, RACE_PAGES * PG, MEM_COMMIT, PAGE_READWRITE);
        ResetWriteWatch(RaceBase, RACE_PAGES * PG);
        ZeroMemory((PVOID)RaceWritten, sizeof(RaceWritten));
        RaceRemaining = 4;
        ResetEvent(RaceStart[(Rounds + 1) % 2]);
        SetEvent(RaceStart[Rounds % 2]);
        WaitForSingleObject(RaceDone, INFINITE);

        Count = WatchedPages(RaceBase, RACE_PAGES * PG, WRITE_WATCH_FLAG_RESET, Pages, RACE_PAGES);
        ok(Count != (ULONG_PTR)-1, "GetWriteWatch failed: %lu\n", GetLastError());
        if (Count == (ULONG_PTR)-1) break;
        for (i = 0; i < RACE_PAGES; i++)
            if (RaceWritten[i] && !Reported(Pages, Count, RaceBase + i * PG)) Missed++;
        Rounds++;
    }

    RaceStop = 1;
    SetEvent(RaceStart[0]);
    SetEvent(RaceStart[1]);
    WaitForMultipleObjects(4, Threads, TRUE, 10000);
    for (i = 0; i < 4; i++) CloseHandle(Threads[i]);
    CloseHandle(RaceStart[0]);
    CloseHandle(RaceStart[1]);
    CloseHandle(RaceDone);
    ok(Missed == 0, "%Iu written pages were not reported in %Iu rounds\n", Missed, Rounds);
    VirtualFree(RaceBase, 0, MEM_RELEASE);
}

/* --- VirtualProtect keeps the watch ---------------------------------------------------------------------------- */

static void
TestProtect(void)
{
    PUCHAR Base = VirtualAlloc(NULL, 4 * PG, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE);
    PVOID Pages[4];
    ULONG_PTR Count;
    DWORD Old;

    ok(Base != NULL, "VirtualAlloc failed: %lu\n", GetLastError());
    if (!Base) return;

    Base[0] = 1;
    ResetWriteWatch(Base, 4 * PG);
    ok(VirtualProtect(Base, PG, PAGE_READONLY, &Old), "VirtualProtect failed: %lu\n", GetLastError());
    ok(VirtualProtect(Base, PG, PAGE_READWRITE, &Old), "VirtualProtect failed: %lu\n", GetLastError());
    Count = WatchedPages(Base, 4 * PG, 0, Pages, 4);
    ok(Count == 0, "Count = %Iu after the protection changes\n", Count);
    Base[0] = 2;
    Count = WatchedPages(Base, 4 * PG, 0, Pages, 4);
    ok(Count == 1 && Pages[0] == Base, "Count = %Iu after a write\n", Count);

    ResetWriteWatch(Base, 4 * PG);
    ok(VirtualProtect(Base + PG, PG, PAGE_READWRITE, &Old), "VirtualProtect failed: %lu\n", GetLastError());
    Base[PG] = 1;
    Count = WatchedPages(Base, 4 * PG, 0, Pages, 4);
    ok(Count == 1 && Pages[0] == Base + PG, "Count = %Iu after READWRITE to READWRITE and a write\n", Count);

    VirtualFree(Base, 0, MEM_RELEASE);
}

/* --- a non-cached read into a watched buffer while another thread resets the watch ---------------------------- */

static volatile LONG ResetStop;
static PUCHAR ResetBase;

static DWORD WINAPI
ResetThread(PVOID Param)
{
    UNREFERENCED_PARAMETER(Param);
    while (!ResetStop) ResetWriteWatch(ResetBase, 64 * PG);
    return 0;
}

static void
TestReadWhileReset(void)
{
    WCHAR Dir[MAX_PATH], Path[MAX_PATH];
    HANDLE File, Thread;
    DWORD Done, End, Error = 0;
    ULONG Ok = 0, Failed = 0;
    PUCHAR Data;

    GetTempPathW(MAX_PATH, Dir);
    GetTempFileNameW(Dir, L"wwt", 0, Path);
    Data = VirtualAlloc(NULL, 64 * PG, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    FillMemory(Data, 64 * PG, 0x5A);
    File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    ok(File != INVALID_HANDLE_VALUE, "CreateFileW failed: %lu\n", GetLastError());
    if (File == INVALID_HANDLE_VALUE) return;
    WriteFile(File, Data, 64 * PG, &Done, NULL);
    CloseHandle(File);
    VirtualFree(Data, 0, MEM_RELEASE);

    File = CreateFileW(Path, GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    ok(File != INVALID_HANDLE_VALUE, "CreateFileW failed: %lu\n", GetLastError());
    if (File == INVALID_HANDLE_VALUE) return;

    ResetBase = VirtualAlloc(NULL, 64 * PG, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE);
    ok(ResetBase != NULL, "VirtualAlloc failed: %lu\n", GetLastError());
    if (!ResetBase) { CloseHandle(File); return; }

    Thread = CreateThread(NULL, 0, ResetThread, NULL, 0, NULL);
    End = GetTickCount() + 2000;
    while (GetTickCount() < End)
    {
        SetFilePointer(File, 0, NULL, FILE_BEGIN);
        if (ReadFile(File, ResetBase, 64 * PG, &Done, NULL) && Done == 64 * PG)
            Ok++;
        else
        {
            Failed++;
            Error = GetLastError();
        }
    }
    ResetStop = 1;
    WaitForSingleObject(Thread, INFINITE);
    CloseHandle(Thread);
    CloseHandle(File);
    ok(Failed == 0, "%lu of %lu reads failed (last error %lu)\n", Failed, Ok + Failed, Error);
    ok(ResetBase[0] == 0x5A && ResetBase[64 * PG - 1] == 0x5A, "the data read is wrong\n");
    VirtualFree(ResetBase, 0, MEM_RELEASE);
}

/* --- a part of the region released through the native call ----------------------------------------------------- */

static void
TestPartialRelease(void)
{
    PUCHAR Base;
    PVOID Free, Pages[32];
    SIZE_T Size;
    ULONG_PTR Count;
    NTSTATUS Status;
    BOOL Faulted = FALSE;
    ULONG i;

    /* The first pages */
    Base = VirtualAlloc(NULL, 32 * PG, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE);
    ok(Base != NULL, "VirtualAlloc failed: %lu\n", GetLastError());
    if (!Base) return;
    Base[20 * PG] = 1;
    Free = Base; Size = 4 * PG;
    Status = NtFreeVirtualMemory(NtCurrentProcess(), &Free, &Size, MEM_RELEASE);
    if (NT_SUCCESS(Status))
    {
        Count = WatchedPages(Base + 4 * PG, 28 * PG, 0, Pages, 32);
        ok(Count == 1 && Pages[0] == Base + 20 * PG, "after releasing the first pages: Count = %Iu, first %p, want %p\n",
           Count, Count && Count != (ULONG_PTR)-1 ? Pages[0] : NULL, Base + 20 * PG);
        Free = Base + 4 * PG;
    }
    else
    {
        trace("releasing the first pages: 0x%lx\n", Status);
        Free = Base;
    }
    Size = 0;
    NtFreeVirtualMemory(NtCurrentProcess(), &Free, &Size, MEM_RELEASE);

    /* A hole in the middle: the pages after it stay committed READWRITE and watched */
    Base = VirtualAlloc(NULL, 32 * PG, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE);
    ok(Base != NULL, "VirtualAlloc failed: %lu\n", GetLastError());
    if (!Base) return;
    for (i = 16; i < 32; i++) (void)*(volatile UCHAR *)(Base + i * PG);
    /* The first read of a page is reported: clear it, so that only the writes below are listed */
    (void)WatchedPages(Base + 16 * PG, 16 * PG, WRITE_WATCH_FLAG_RESET, Pages, 32);
    Base[17 * PG] = 1;
    Free = Base + 8 * PG; Size = 4 * PG;
    Status = NtFreeVirtualMemory(NtCurrentProcess(), &Free, &Size, MEM_RELEASE);
    if (NT_SUCCESS(Status))
    {
        _SEH2_TRY
        {
            Base[20 * PG] = 1;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Faulted = TRUE;
        }
        _SEH2_END;
        ok(!Faulted, "a write to a committed READWRITE page after the hole faulted\n");
        Count = WatchedPages(Base + 12 * PG, 20 * PG, 0, Pages, 32);
        ok(Count == 2 && Pages[0] == Base + 17 * PG && Pages[1] == Base + 20 * PG,
           "after the hole: Count = %Iu\n", Count);
        Free = Base + 12 * PG; Size = 0;
        NtFreeVirtualMemory(NtCurrentProcess(), &Free, &Size, MEM_RELEASE);
    }
    else
    {
        trace("releasing pages in the middle: 0x%lx\n", Status);
    }
    Free = Base; Size = 0;
    NtFreeVirtualMemory(NtCurrentProcess(), &Free, &Size, MEM_RELEASE);
}

/* --- threads (their TEB and its VAD) made while write watch allocations come and go --------------------------------- */

static DWORD WINAPI
ChurnThread(PVOID Param)
{
    /* The thread writes its own stack and TEB pages: those faults must not be taken for faults of a watched region */
    volatile UCHAR Local[256];
    ULONG i;

    for (i = 0; i < sizeof(Local); i += 64)
        Local[i] = (UCHAR)i;
    return (DWORD)(ULONG_PTR)Param;
}

static void
TestVadChurn(void)
{
    ULONG i, Made = 0, Bad = 0;
    PVOID Pages[4];

    for (i = 0; i < 3000; i++)
    {
        /* Sizes that give write watch VADs of different lengths: the pool block of one is the next one's candidate */
        SIZE_T Size = (SIZE_T)((i % 7) + 1) * 0x10000 + (SIZE_T)(i % 3) * 0x2000000;
        PUCHAR Base = VirtualAlloc(NULL, Size, MEM_RESERVE | MEM_WRITE_WATCH, PAGE_READWRITE);
        HANDLE Thread;
        DWORD Code = 0;

        if (!Base)
        {
            Bad++;
            break;
        }
        if (VirtualAlloc(Base, PG, MEM_COMMIT, PAGE_READWRITE))
            Base[0] = (UCHAR)i;
        VirtualFree(Base, 0, MEM_RELEASE);

        Thread = CreateThread(NULL, 0, ChurnThread, (PVOID)(ULONG_PTR)i, 0, NULL);
        if (!Thread)
        {
            Bad++;
            break;
        }
        if (WaitForSingleObject(Thread, 10000) != WAIT_OBJECT_0 || !GetExitCodeThread(Thread, &Code) || Code != i)
            Bad++;
        CloseHandle(Thread);
        Made++;
    }
    ok(Bad == 0, "%lu failures in %lu rounds\n", Bad, Made);
    ok(Made == 3000, "only %lu rounds\n", Made);

    /* A region made after the churn still reports its writes */
    {
        PUCHAR Base = VirtualAlloc(NULL, 4 * PG, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE);

        ok(Base != NULL, "VirtualAlloc failed: %lu\n", GetLastError());
        if (Base)
        {
            Base[2 * PG] = 1;
            ok(WatchedPages(Base, 4 * PG, WRITE_WATCH_FLAG_RESET, Pages, 4) == 1, "GetWriteWatch after the churn: %lu\n", GetLastError());
            ok(Reported(Pages, 1, Base + 2 * PG), "page 2 not reported\n");
            VirtualFree(Base, 0, MEM_RELEASE);
        }
    }
}

/* --- a TEB is never a write watch region, whatever its VAD's pool block held before ------------------------------- */

typedef HRESULT (WINAPI *PSET_THREAD_DESCRIPTION)(HANDLE, PCWSTR);

static void
TestStaleVadBlock(void)
{
    PSET_THREAD_DESCRIPTION pSetThreadDescription;
    PUCHAR Watched;
    PVOID Pages[4];
    ULONG i, Made = 0, Bad = 0, Accepted = 0;

    pSetThreadDescription = (PSET_THREAD_DESCRIPTION)GetProcAddress(GetModuleHandleW(L"kernel32.dll"),
                                                                    "SetThreadDescription");
    if (!pSetThreadDescription)
    {
        skip("SetThreadDescription is not available\n");
        return;
    }

    /* The process has a write watch allocation, so its faults are looked at */
    Watched = VirtualAlloc(NULL, 16 * PG, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE);
    ok(Watched != NULL, "VirtualAlloc failed: %lu\n", GetLastError());
    if (!Watched)
        return;

    /* In a Debug build, the TEB VADs this thread makes from now on start the way a pool block that held a write watch
       VAD would leave them (MiDbgIsStaleVadThread); in any build, the TEB must not become a write watch region */
    ok(SUCCEEDED(pSetThreadDescription(GetCurrentThread(), L"MmDbgStaleVad")), "SetThreadDescription failed\n");

    for (i = 0; i < 32; i++)
    {
        THREAD_BASIC_INFORMATION Info;
        ULONG_PTR Count = RTL_NUMBER_OF(Pages);
        ULONG Granularity = 0;
        DWORD Code = 0;
        HANDLE Thread;

        Thread = CreateThread(NULL, 0, ChurnThread, (PVOID)(ULONG_PTR)i, CREATE_SUSPENDED, NULL);
        if (!Thread)
        {
            Bad++;
            break;
        }
        Made++;

        if (NT_SUCCESS(NtQueryInformationThread(Thread, ThreadBasicInformation, &Info, sizeof(Info), NULL)) &&
            Info.TebBaseAddress)
        {
            if (GetWriteWatch(0, Info.TebBaseAddress, PG, Pages, &Count, &Granularity) == 0)
                Accepted++;
        }
        else
        {
            Bad++;
        }

        ResumeThread(Thread);
        if (WaitForSingleObject(Thread, 10000) != WAIT_OBJECT_0 || !GetExitCodeThread(Thread, &Code) || Code != i)
            Bad++;
        CloseHandle(Thread);
    }

    pSetThreadDescription(GetCurrentThread(), L"");

    ok(Accepted == 0, "GetWriteWatch accepted the TEB of %lu of %lu threads\n", Accepted, Made);
    ok(Bad == 0, "%lu failures in %lu threads\n", Bad, Made);
    ok(Made == 32, "only %lu threads\n", Made);

    /* The real write watch region is not disturbed */
    Watched[3 * PG] = 1;
    ok(WatchedPages(Watched, 16 * PG, WRITE_WATCH_FLAG_RESET, Pages, RTL_NUMBER_OF(Pages)) == 1,
       "GetWriteWatch after the threads: %lu\n", GetLastError());
    ok(Reported(Pages, 1, Watched + 3 * PG), "page 3 not reported\n");
    VirtualFree(Watched, 0, MEM_RELEASE);
}

/* --- the first touch of a page by a read ------------------------------------------------------------------------ */

static void
TestFirstRead(void)
{
    PUCHAR Base = VirtualAlloc(NULL, 8 * PG, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE);
    PVOID Pages[8];
    ULONG_PTR Count;
    volatile UCHAR Sink;

    ok(Base != NULL, "VirtualAlloc failed: %lu\n", GetLastError());
    if (!Base) return;

    /* A page that was never touched and is read first is reported: the read maps it for the first time */
    Sink = Base[5 * PG];
    (void)Sink;
    Count = WatchedPages(Base, 8 * PG, 0, Pages, 8);
    ok(Count == 1 && Pages[0] == Base + 5 * PG, "Count = %Iu after a read of an untouched page\n", Count);

    /* Once reported and reset, a read of the same page reports nothing */
    ResetWriteWatch(Base, 8 * PG);
    Sink = Base[5 * PG];
    Count = WatchedPages(Base, 8 * PG, 0, Pages, 8);
    ok(Count == 0, "Count = %Iu after a read of a page that was reset\n", Count);

    /* A write to a page that a read mapped is reported once the watch was reset */
    Sink = Base[6 * PG];
    ResetWriteWatch(Base, 8 * PG);
    Base[6 * PG] = 1;
    Count = WatchedPages(Base, 8 * PG, 0, Pages, 8);
    ok(Count == 1 && Pages[0] == Base + 6 * PG, "Count = %Iu after a write behind a read\n", Count);

    VirtualFree(Base, 0, MEM_RELEASE);
}

/* --- two threads write while a third resets: no write is missed ------------------------------------------------- */

#define MW_PAGES 256
static PUCHAR MwBase;
static volatile LONG MwStop;
static volatile LONG MwStarted[MW_PAGES], MwDone[MW_PAGES];

static DWORD WINAPI
MissedWriteThread(PVOID Param)
{
    ULONG Seed = (ULONG)(ULONG_PTR)Param * 2654435761u + 1;
    volatile UCHAR Sink;

    while (!MwStop)
    {
        ULONG p;

        Seed = Seed * 1664525u + 1013904223u;
        p = (Seed >> 8) % MW_PAGES;
        /* Half of the writes come after a read of the page, which may be the first touch */
        if (Seed & 0x80000000)
        {
            Sink = MwBase[p * PG];
            (void)Sink;
        }
        InterlockedIncrement(&MwStarted[p]);
        MwBase[p * PG + 1] = (UCHAR)Seed;
        InterlockedIncrement(&MwDone[p]);
    }
    return 0;
}

/* One batch: a write that started after the previous batch returned and is complete before this one is called
   must be listed by it. Before holds the number of writes started when the previous batch returned; more writes
   completed now than were started then means at least one of the completed ones started later */
static ULONG
MissedWriteBatch(LONG *Before)
{
    PVOID Pages[MW_PAGES];
    ULONG_PTR Count = MW_PAGES;
    ULONG Granularity, i, Missed = 0;
    LONG Now[MW_PAGES];
    BOOLEAN Listed[MW_PAGES] = { 0 };

    for (i = 0; i < MW_PAGES; i++) Now[i] = MwDone[i];
    if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, MwBase, MW_PAGES * PG, Pages, &Count, &Granularity) != 0)
        return 0xFFFF;
    for (i = 0; i < Count; i++) Listed[((PUCHAR)Pages[i] - MwBase) / PG] = TRUE;
    for (i = 0; i < MW_PAGES; i++)
    {
        if (Now[i] > Before[i] && !Listed[i]) Missed++;
        Before[i] = MwStarted[i];
    }
    return Missed;
}

static ULONG
RunMissedWrites(DWORD Milliseconds, ULONG *Rounds)
{
    DWORD End = GetTickCount() + Milliseconds;
    ULONG Missed = 0;

    *Rounds = 0;
    while ((LONG)(End - GetTickCount()) > 0)
    {
        HANDLE Threads[2];
        LONG Before[MW_PAGES];
        DWORD RoundEnd = GetTickCount() + 200;
        ULONG i;

        MwBase = VirtualAlloc(NULL, MW_PAGES * PG, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE);
        if (!MwBase) return 0xFFFF;
        MwStop = 0;
        for (i = 0; i < MW_PAGES; i++) MwStarted[i] = MwDone[i] = 0;
        for (i = 0; i < MW_PAGES; i++) Before[i] = 0;
        Threads[0] = CreateThread(NULL, 0, MissedWriteThread, (PVOID)1, 0, NULL);
        Threads[1] = CreateThread(NULL, 0, MissedWriteThread, (PVOID)2, 0, NULL);
        while ((LONG)(RoundEnd - GetTickCount()) > 0)
            Missed += MissedWriteBatch(Before);
        MwStop = 1;
        WaitForMultipleObjects(2, Threads, TRUE, INFINITE);
        CloseHandle(Threads[0]);
        CloseHandle(Threads[1]);
        Missed += MissedWriteBatch(Before);
        VirtualFree(MwBase, 0, MEM_RELEASE);
        (*Rounds)++;
    }
    return Missed;
}

/* --- the result array becomes inaccessible while GetWriteWatch runs -------------------------------------------- */

#define CF_PAGES 3000

static PUCHAR CfPage;
static volatile LONG CfPhase, CfStop, CfIdle;

/* While CfPhase is set, the page CfPage flips between no access and read/write as fast as it can; it is read/write
   whenever the thread says it is idle */
static DWORD WINAPI
CfFlipper(PVOID Param)
{
    DWORD Old;

    while (!CfStop)
    {
        if (!CfPhase)
        {
            CfIdle = 1;
            Sleep(0);
            continue;
        }
        CfIdle = 0;
        VirtualProtect(CfPage, PG, PAGE_NOACCESS, &Old);
        VirtualProtect(CfPage, PG, PAGE_READWRITE, &Old);
    }
    return 0;
}

/* The call that fails because it could not store its result: the system goes on, and the call after it succeeds. Which
   pages the failed call took with it is not checked: Windows takes pages away in this case too, in the 32-bit and in
   the 64-bit build (the reset has been done when the store fails), so only the number is traced */
static void
TestCopyFault(void)
{
    SYSTEM_INFO Info;
    PUCHAR Region, First, Second;
    SIZE_T ArraySize = (CF_PAGES * sizeof(PVOID) + PG - 1) & ~(SIZE_T)(PG - 1);
    HANDLE Thread;
    DWORD End;
    ULONG_PTR Rounds = 0, Failed = 0, Lost = 0, i, Count;
    ULONG Granularity;
    UCHAR Seen[CF_PAGES];

    GetSystemInfo(&Info);
    if (Info.dwNumberOfProcessors < 2)
    {
        skip("one processor: the array cannot be taken away during the call\n");
        return;
    }

    Region = VirtualAlloc(NULL, CF_PAGES * PG, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE);
    First = VirtualAlloc(NULL, ArraySize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    Second = VirtualAlloc(NULL, ArraySize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    ok(Region && First && Second, "VirtualAlloc failed: %lu\n", GetLastError());
    if (!Region || !First || !Second)
        return;

    CfPage = First + ArraySize - PG;
    CfPhase = CfStop = 0;
    Thread = CreateThread(NULL, 0, CfFlipper, NULL, 0, NULL);
    SetThreadPriority(Thread, THREAD_PRIORITY_ABOVE_NORMAL);

    End = GetTickCount() + 3000;
    while ((LONG)(End - GetTickCount()) > 0)
    {
        DWORD Error;

        for (i = 0; i < CF_PAGES; i++) Region[i * PG] = 1;
        ZeroMemory(First, ArraySize);
        Count = CF_PAGES;
        CfIdle = 0;
        CfPhase = 1;
        Error = GetWriteWatch(WRITE_WATCH_FLAG_RESET, Region, CF_PAGES * PG, (PVOID *)First, &Count, &Granularity);
        CfPhase = 0;
        while (!CfIdle) Sleep(0);
        Rounds++;
        if (Error == 0)
        {
            ResetWriteWatch(Region, CF_PAGES * PG);
            continue;
        }

        Failed++;
        Count = CF_PAGES;
        ZeroMemory(Seen, sizeof(Seen));
        if (GetWriteWatch(0, Region, CF_PAGES * PG, (PVOID *)Second, &Count, &Granularity) != 0)
        {
            ok(0, "GetWriteWatch after the failed call failed: %lu\n", GetLastError());
            break;
        }
        for (i = 0; i < Count; i++) Seen[((PUCHAR)((PVOID *)Second)[i] - Region) / PG] = 1;
        for (i = 0; i < CF_PAGES && ((PVOID *)First)[i]; i++) Seen[((PUCHAR)((PVOID *)First)[i] - Region) / PG] = 1;
        for (i = 0; i < CF_PAGES; i++) if (!Seen[i]) Lost++;
        ResetWriteWatch(Region, CF_PAGES * PG);
    }

    CfStop = 1;
    WaitForSingleObject(Thread, 10000);
    CloseHandle(Thread);
    if (Failed == 0)
        skip("no call failed in %Iu rounds\n", Rounds);
    else
        trace("%Iu written pages were in neither result in %Iu failed calls of %Iu\n", Lost, Failed, Rounds);

    VirtualFree(Region, 0, MEM_RELEASE);
    VirtualFree(First, 0, MEM_RELEASE);
    VirtualFree(Second, 0, MEM_RELEASE);
}

START_TEST(WriteWatch)
{
    PUCHAR Base = VirtualAlloc(NULL, PG, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE);
    PVOID Pages[1];

    if (!Base)
    {
        skip("MEM_WRITE_WATCH is not supported: %lu\n", GetLastError());
        return;
    }
    Base[0] = 1;
    ok(WatchedPages(Base, PG, WRITE_WATCH_FLAG_RESET, Pages, 1) == 1, "GetWriteWatch failed: %lu\n", GetLastError());
    VirtualFree(Base, 0, MEM_RELEASE);

    TestProtect();
    TestFirstRead();
    {
        ULONG Rounds, Missed = RunMissedWrites(3000, &Rounds);

        ok(Missed == 0, "%lu writes were missed in %lu rounds\n", Missed, Rounds);
    }
    TestPartialRelease();
    TestReadWhileReset();
    TestFirstTouchRace();
    TestVadChurn();
    TestStaleVadBlock();
    TestCopyFault();
}
