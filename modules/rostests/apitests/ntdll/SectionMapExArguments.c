/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NtMapViewOfSectionEx and NtFreeVirtualMemory: the normal calls, pointers that cannot be used, and
 *              a base address that changes while the call works
 *
 * Nothing here asserts how Windows answers beyond success for the normal calls and an access violation
 * for pointers that are not mapped.
 */

#include "precomp.h"

typedef NTSTATUS (NTAPI *FN_NtMapViewOfSectionEx)(HANDLE, HANDLE, PVOID *, PLARGE_INTEGER, PSIZE_T, ULONG, ULONG,
                                                  MEM_EXTENDED_PARAMETER *, ULONG);

#define GRANULE 0x10000
#define LOWEST  0x20000000UL
#define HIGHEST 0x4FFFFFFFUL
/* free on both a 32-bit and a 64-bit process; outside [LOWEST, HIGHEST] */
#define OUTSIDE 0x60000000UL

static FN_NtMapViewOfSectionEx pNtMapViewOfSectionEx;
static HANDLE g_Section;
static volatile LONG g_Stop;
static PVOID *g_FlipBase;

static DWORD WINAPI FlipBaseThread(PVOID Arg)
{
    ULONG n = 0;

    UNREFERENCED_PARAMETER(Arg);
    while (!g_Stop)
    {
        *(volatile PVOID *)g_FlipBase = (n++ & 1) ? (PVOID)(ULONG_PTR)OUTSIDE : NULL;
    }
    return 0;
}

static void TestNormal(void)
{
    LARGE_INTEGER Offset;
    NTSTATUS Status;
    PVOID Base;
    SIZE_T Size;
    MEM_EXTENDED_PARAMETER Parameter;
    MEM_ADDRESS_REQUIREMENTS Requirements;

    Offset.QuadPart = 0;
    Base = NULL;
    Size = 0;
    Status = pNtMapViewOfSectionEx(g_Section, NtCurrentProcess(), &Base, &Offset, &Size, 0, PAGE_READWRITE, NULL, 0);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok(Base != NULL && Size == GRANULE, "view %p size %lx\n", Base, (ULONG)Size);
    if (NT_SUCCESS(Status))
        NtUnmapViewOfSection(NtCurrentProcess(), Base);

    memset(&Requirements, 0, sizeof(Requirements));
    Requirements.LowestStartingAddress = (PVOID)(ULONG_PTR)LOWEST;
    Requirements.HighestEndingAddress = (PVOID)(ULONG_PTR)HIGHEST;
    memset(&Parameter, 0, sizeof(Parameter));
    Parameter.Type = MemExtendedParameterAddressRequirements;
    Parameter.Pointer = &Requirements;
    Base = NULL;
    Size = GRANULE;
    Status = pNtMapViewOfSectionEx(g_Section, NtCurrentProcess(), &Base, &Offset, &Size, 0, PAGE_READWRITE, &Parameter, 1);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok((ULONG_PTR)Base >= LOWEST && (ULONG_PTR)Base + Size - 1 <= HIGHEST, "view %p outside the requirement\n", Base);
    if (NT_SUCCESS(Status))
        NtUnmapViewOfSection(NtCurrentProcess(), Base);
}

static void TestBadPointers(void)
{
    LARGE_INTEGER Offset;
    NTSTATUS Status;
    PVOID Base;
    SIZE_T Size;
    MEM_EXTENDED_PARAMETER Parameter;
    MEM_ADDRESS_REQUIREMENTS Requirements;
    PVOID Bad = (PVOID)(ULONG_PTR)0x10;

    Offset.QuadPart = 0;
    memset(&Requirements, 0, sizeof(Requirements));
    Requirements.LowestStartingAddress = (PVOID)(ULONG_PTR)LOWEST;
    Requirements.HighestEndingAddress = (PVOID)(ULONG_PTR)HIGHEST;
    memset(&Parameter, 0, sizeof(Parameter));
    Parameter.Type = MemExtendedParameterAddressRequirements;
    Parameter.Pointer = &Requirements;

    Size = GRANULE;
    Status = pNtMapViewOfSectionEx(g_Section, NtCurrentProcess(), Bad, &Offset, &Size, 0, PAGE_READWRITE, NULL, 0);
    ok_ntstatus(Status, STATUS_ACCESS_VIOLATION);

    Base = NULL;
    Status = pNtMapViewOfSectionEx(g_Section, NtCurrentProcess(), &Base, &Offset, Bad, 0, PAGE_READWRITE, NULL, 0);
    ok_ntstatus(Status, STATUS_ACCESS_VIOLATION);

    Base = NULL;
    Status = pNtMapViewOfSectionEx(g_Section, NtCurrentProcess(), &Base, &Offset, Bad, 0, PAGE_READWRITE, &Parameter, 1);
    ok_ntstatus(Status, STATUS_ACCESS_VIOLATION);
    ok(Base == NULL, "Base = %p\n", Base);
}

/* Is a view of the section mapped at Address (as its own allocation)? Unmap it if so */
static BOOL UnmapViewAt(PVOID Address)
{
    MEMORY_BASIC_INFORMATION mbi;

    if (VirtualQuery(Address, &mbi, sizeof(mbi)) != sizeof(mbi))
        return FALSE;
    if (mbi.State != MEM_COMMIT || mbi.Type != MEM_MAPPED || mbi.AllocationBase != Address)
        return FALSE;
    NtUnmapViewOfSection(NtCurrentProcess(), Address);
    return TRUE;
}

/* The base address is read once: a view with a requirement never lands outside it. The views are found by
   asking the address space, as the pointer of the call is being changed under it */
static void TestBaseRace(void)
{
    LARGE_INTEGER Offset;
    MEMORY_BASIC_INFORMATION mbi;
    NTSTATUS Status;
    PVOID Base;
    SIZE_T Size;
    MEM_EXTENDED_PARAMETER Parameter;
    MEM_ADDRESS_REQUIREMENTS Requirements;
    HANDLE hThread;
    DWORD End;
    ULONG Outside = 0, Maps = 0;
    ULONG_PTR Address;

    if (VirtualQuery((PVOID)(ULONG_PTR)OUTSIDE, &mbi, sizeof(mbi)) != sizeof(mbi) || mbi.State != MEM_FREE ||
        mbi.RegionSize < GRANULE)
    {
        skip("the address %lx is not free\n", OUTSIDE);
        return;
    }

    Offset.QuadPart = 0;
    memset(&Requirements, 0, sizeof(Requirements));
    Requirements.LowestStartingAddress = (PVOID)(ULONG_PTR)LOWEST;
    Requirements.HighestEndingAddress = (PVOID)(ULONG_PTR)HIGHEST;
    memset(&Parameter, 0, sizeof(Parameter));
    Parameter.Type = MemExtendedParameterAddressRequirements;
    Parameter.Pointer = &Requirements;

    g_FlipBase = &Base;
    Base = NULL;
    g_Stop = 0;
    hThread = CreateThread(NULL, 0, FlipBaseThread, NULL, 0, NULL);
    ok(hThread != NULL, "CreateThread: %lu\n", GetLastError());
    if (!hThread)
        return;

    End = GetTickCount() + 1500;
    while (GetTickCount() < End)
    {
        Size = GRANULE;
        Status = pNtMapViewOfSectionEx(g_Section, NtCurrentProcess(), &Base, &Offset, &Size, 0, PAGE_READWRITE, &Parameter, 1);
        if (!NT_SUCCESS(Status))
            continue;
        Maps++;
        if (UnmapViewAt((PVOID)(ULONG_PTR)OUTSIDE))
            Outside++;
        for (Address = LOWEST; Address < HIGHEST; )
        {
            if (VirtualQuery((PVOID)Address, &mbi, sizeof(mbi)) != sizeof(mbi))
                break;
            if (mbi.State == MEM_COMMIT && mbi.Type == MEM_MAPPED && mbi.AllocationBase == mbi.BaseAddress)
                NtUnmapViewOfSection(NtCurrentProcess(), mbi.BaseAddress);
            Address = (ULONG_PTR)mbi.BaseAddress + mbi.RegionSize;
        }
    }
    g_Stop = 1;
    WaitForSingleObject(hThread, 10000);
    CloseHandle(hThread);
    ok(Outside == 0, "%lu of %lu views were outside the address requirement\n", Outside, Maps);
}

static void TestFreeVirtualMemory(void)
{
    NTSTATUS Status;
    PVOID Base = NULL;
    SIZE_T Size = 0x3000;
    SYSTEM_INFO si;
    PVOID End;

    Status = NtAllocateVirtualMemory(NtCurrentProcess(), &Base, 0, &Size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Size = 0;
        Status = NtFreeVirtualMemory(NtCurrentProcess(), &Base, &Size, MEM_RELEASE);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok(Size == 0x3000, "Size = %lx\n", (ULONG)Size);
    }

    Base = (PVOID)(ULONG_PTR)0x10000;
    Status = NtFreeVirtualMemory(NtCurrentProcess(), &Base, (PSIZE_T)(ULONG_PTR)0x10, MEM_RELEASE);
    ok_ntstatus(Status, STATUS_ACCESS_VIOLATION);

    /* The last four bytes below the end of the user addresses: a size that is not wholly there
       (a 32-bit process under WoW64 has other addresses there: native only) */
#ifdef _WIN64
    GetSystemInfo(&si);
    End = (PUCHAR)si.lpMaximumApplicationAddress + 1 - 4;
    Base = (PVOID)(ULONG_PTR)0x10000;
    Status = NtFreeVirtualMemory(NtCurrentProcess(), &Base, (PSIZE_T)End, MEM_RELEASE);
    ok_ntstatus(Status, STATUS_ACCESS_VIOLATION);
#else
    UNREFERENCED_PARAMETER(si);
    UNREFERENCED_PARAMETER(End);
#endif
}

START_TEST(SectionMapExArguments)
{
    LARGE_INTEGER MaximumSize;
    NTSTATUS Status;

    pNtMapViewOfSectionEx = (FN_NtMapViewOfSectionEx)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtMapViewOfSectionEx");
    TestFreeVirtualMemory();
    if (!pNtMapViewOfSectionEx)
    {
        skip("NtMapViewOfSectionEx is not there\n");
        return;
    }

    MaximumSize.QuadPart = GRANULE;
    Status = NtCreateSection(&g_Section, SECTION_ALL_ACCESS, NULL, &MaximumSize, PAGE_READWRITE, SEC_COMMIT, NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    TestNormal();
    TestBadPointers();
    TestBaseRace();
    NtClose(g_Section);
}
