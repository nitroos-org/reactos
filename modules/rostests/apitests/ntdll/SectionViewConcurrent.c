/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Protection changes of one file view from several threads while another thread writes
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <pseh/pseh2.h>

#define VIEW_PAGES   32
#define ROW_SECONDS  8

static volatile LONG g_Stop;

typedef struct _WORKER
{
    PUCHAR View;
    ULONG First;
    ULONG Count;
    ULONG ProtectA;
    ULONG ProtectB;
    ULONG Mode;     /* 0 protect, 1 write, 2 guard */
    LONG Failures;
    LONG Rounds;
} WORKER;

static DWORD WINAPI WorkerThread(PVOID Param)
{
    WORKER *W = Param;
    ULONG Old, Seed = (ULONG)(ULONG_PTR)W ^ GetCurrentThreadId();
    ULONG Round = 0, Spin = 0;

    while (!g_Stop)
    {
        Seed = Seed * 1103515245 + 12345;
        if (W->Mode == 0)
        {
            ULONG Protect = (Round++ & 1) ? W->ProtectB : W->ProtectA;
            if (!VirtualProtect(W->View + W->First * PAGE_SIZE, W->Count * PAGE_SIZE, Protect, &Old))
                InterlockedIncrement(&W->Failures);
        }
        else if (W->Mode == 1)
        {
            ULONG Page = (Seed >> 16) % VIEW_PAGES;
            _SEH2_TRY
            {
                W->View[Page * PAGE_SIZE + 8] = (UCHAR)Seed;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                /* the page may be read-only or no-access at this moment */
            }
            _SEH2_END;
        }
        else
        {
            PUCHAR Page = W->View + W->First * PAGE_SIZE;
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

static LONG QueryCommit(SIZE_T *Pagefile)
{
    SYSTEM_PERFORMANCE_INFORMATION Info;
    VM_COUNTERS Vm;

    NtQueryInformationProcess(NtCurrentProcess(), ProcessVmCounters, &Vm, sizeof(Vm), NULL);
    *Pagefile = Vm.PagefileUsage / PAGE_SIZE;
    if (!NT_SUCCESS(NtQuerySystemInformation(SystemPerformanceInformation, &Info, sizeof(Info), NULL)))
        return -1;
    return (LONG)Info.CommittedPages;
}

/* The regions tile the view exactly once and every page has one of the protections the workers use */
static void CheckTiling(PUCHAR Base, const ULONG *Allowed, ULONG AllowedCount, const char *What)
{
    PUCHAR Address = Base;
    MEMORY_BASIC_INFORMATION Mbi;
    ULONG i;
    BOOLEAN Found;

    while (Address < Base + VIEW_PAGES * PAGE_SIZE)
    {
        if (VirtualQuery(Address, &Mbi, sizeof(Mbi)) != sizeof(Mbi))
        {
            ok(0, "%s: VirtualQuery(%p) failed %lu\n", What, Address, GetLastError());
            return;
        }
        if (Mbi.BaseAddress != Address || Mbi.RegionSize == 0 || (Mbi.RegionSize & (PAGE_SIZE - 1)) ||
            Address + Mbi.RegionSize > Base + VIEW_PAGES * PAGE_SIZE)
        {
            ok(0, "%s: region at %p: base %p size 0x%lx\n", What, Address, Mbi.BaseAddress, (ULONG)Mbi.RegionSize);
            return;
        }
        for (i = 0, Found = FALSE; i < AllowedCount; i++)
            Found |= (Mbi.Protect == Allowed[i]);
        ok(Found, "%s: region at %p has protection 0x%lx\n", What, Address, Mbi.Protect);
        Address += Mbi.RegionSize;
    }
    ok(Address == Base + VIEW_PAGES * PAGE_SIZE, "%s: regions end at %p\n", What, Address);
}

static void RunRow(ULONG MappingProtect, ULONG MapAccess, ULONG ProtectA, ULONG ProtectB, ULONG GuardRow, const char *What)
{
    WCHAR Path[MAX_PATH], Name[MAX_PATH];
    HANDLE File, Mapping, Thread[3];
    PUCHAR View;
    WORKER W[3];
    ULONG Allowed[3];
    SIZE_T PagefileBefore, PagefileAfter;
    LONG CommitBefore, CommitAfter;
    ULONG i;

    GetTempPathW(_countof(Path), Path);
    GetTempFileNameW(Path, L"svc", 0, Name);
    File = CreateFileW(Name, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    ok(File != INVALID_HANDLE_VALUE, "%s: CreateFile failed %lu\n", What, GetLastError());
    if (File == INVALID_HANDLE_VALUE)
        return;
    /* A copy-on-write mapping needs the file to have its size already */
    SetFilePointer(File, VIEW_PAGES * PAGE_SIZE, NULL, FILE_BEGIN);
    SetEndOfFile(File);
    Mapping = CreateFileMappingW(File, NULL, MappingProtect, 0, VIEW_PAGES * PAGE_SIZE, NULL);
    ok(Mapping != NULL, "%s: CreateFileMapping failed %lu\n", What, GetLastError());
    if (!Mapping)
    {
        CloseHandle(File);
        return;
    }

    CommitBefore = QueryCommit(&PagefileBefore);

    View = MapViewOfFile(Mapping, MapAccess, 0, 0, 0);
    ok(View != NULL, "%s: MapViewOfFile failed %lu\n", What, GetLastError());
    if (View)
    {
        for (i = 0; i < 3; i++)
        {
            RtlZeroMemory(&W[i], sizeof(W[i]));
            W[i].View = View;
        }
        if (GuardRow)
        {
            /* Two threads re-arm and touch the same guard page, the third writes around it */
            W[0].Mode = W[1].Mode = 2;
            W[0].First = W[1].First = 5;
            W[2].Mode = 1;
            Allowed[0] = PAGE_READWRITE;
            Allowed[1] = PAGE_READWRITE | PAGE_GUARD;
            Allowed[2] = PAGE_READWRITE;
        }
        else
        {
            /* Two threads protect overlapping halves, the third writes */
            W[0].First = 0;  W[0].Count = VIEW_PAGES / 2;
            W[0].ProtectA = ProtectA; W[0].ProtectB = ProtectB;
            W[1].First = VIEW_PAGES / 4;  W[1].Count = VIEW_PAGES / 2;
            W[1].ProtectA = ProtectB; W[1].ProtectB = ProtectA;
            W[2].Mode = 1;
            Allowed[0] = ProtectA;
            Allowed[1] = ProtectB;
            Allowed[2] = ProtectA;
        }

        g_Stop = 0;
        for (i = 0; i < 3; i++)
        {
            Thread[i] = CreateThread(NULL, 0, WorkerThread, &W[i], 0, NULL);
            ok(Thread[i] != NULL, "%s: CreateThread failed %lu\n", What, GetLastError());
        }
        Sleep(ROW_SECONDS * 1000);
        g_Stop = 1;
        for (i = 0; i < 3; i++)
        {
            if (Thread[i])
            {
                ok(WaitForSingleObject(Thread[i], 20000) == WAIT_OBJECT_0, "%s: worker %lu did not finish\n", What, i);
                CloseHandle(Thread[i]);
            }
        }
        trace("%s: rounds %ld %ld %ld, failed protects %ld %ld\n", What, W[0].Rounds, W[1].Rounds, W[2].Rounds,
              W[0].Failures, W[1].Failures);
        ok(W[0].Failures == 0 && W[1].Failures == 0, "%s: protection changes failed %ld %ld times\n",
           What, W[0].Failures, W[1].Failures);

        CheckTiling(View, Allowed, 3, What);
        ok(UnmapViewOfFile(View), "%s: unmap failed %lu\n", What, GetLastError());
    }
    CloseHandle(Mapping);
    CloseHandle(File);

    CommitAfter = QueryCommit(&PagefileAfter);
    ok((LONG)PagefileAfter <= (LONG)PagefileBefore + 64, "%s: process commit %lu pages before, %lu after\n",
       What, (ULONG)PagefileBefore, (ULONG)PagefileAfter);
    ok(CommitAfter <= CommitBefore + 512, "%s: system commit %ld pages before, %ld after\n", What, CommitBefore, CommitAfter);
}

START_TEST(SectionViewConcurrentFile)
{
    RunRow(PAGE_READWRITE, FILE_MAP_WRITE, PAGE_READONLY, PAGE_READWRITE, 0, "file view");
}

START_TEST(SectionViewConcurrentCopy)
{
    RunRow(PAGE_WRITECOPY, FILE_MAP_COPY, PAGE_WRITECOPY, PAGE_READWRITE, 0, "copy view");
}

START_TEST(SectionViewConcurrentGuard)
{
    RunRow(PAGE_READWRITE, FILE_MAP_WRITE, 0, 0, 1, "guard view");
}
