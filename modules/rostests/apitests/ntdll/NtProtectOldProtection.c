/*
 * PROJECT:         ReactOS API Tests
 * LICENSE:         GPLv2+ - See COPYING in the top level directory
 * PURPOSE:         The old protection that NtProtectVirtualMemory reports when it refuses a change
 *
 * Windows Server 2022 (measured, 64-bit and 32-bit callers) writes PAGE_NOACCESS (1) to the old protection
 * output of every call that fails with STATUS_CONFLICTING_ADDRESSES, i.e. of every range that is not inside
 * one allocation. The output must always be a defined value: it was whatever the kernel stack held.
 * The rows fill the output with a pattern first, so that a value that was not written is seen too.
 */

#include "precomp.h"

#define VIEW_PAGES_SIZE 0x10000

enum { K_FREE, K_RESERVED, K_PRIVATE, K_MAX };
static const char *KindName[K_MAX] = { "free", "reserved", "private" };

static const ULONG Patterns[] = { 0xDEADBEEF, 0x00000000, 0x12345678 };

static
PUCHAR
FindHole(SIZE_T Size)
{
    PVOID Base = NULL;
    SIZE_T RegionSize = Size;
    NTSTATUS Status;

    Status = NtAllocateVirtualMemory(NtCurrentProcess(), &Base, 0, &RegionSize, MEM_RESERVE, PAGE_NOACCESS);
    if (!NT_SUCCESS(Status))
        return NULL;
    RegionSize = 0;
    Status = NtFreeVirtualMemory(NtCurrentProcess(), &Base, &RegionSize, MEM_RELEASE);
    ok_ntstatus(Status, STATUS_SUCCESS);
    return Base;
}

static
BOOLEAN
MakeRegion(int Kind, PUCHAR Address)
{
    PVOID Base = Address;
    SIZE_T Size = VIEW_PAGES_SIZE;
    NTSTATUS Status;

    if (Kind == K_FREE)
        return TRUE;
    Status = NtAllocateVirtualMemory(NtCurrentProcess(),
                                     &Base,
                                     0,
                                     &Size,
                                     (Kind == K_PRIVATE) ? (MEM_RESERVE | MEM_COMMIT) : MEM_RESERVE,
                                     PAGE_READWRITE);
    ok_ntstatus(Status, STATUS_SUCCESS);
    return NT_SUCCESS(Status);
}

static
VOID
DropRegion(int Kind, PUCHAR Address)
{
    PVOID Base = Address;
    SIZE_T Size = 0;

    if (Kind != K_FREE)
        NtFreeVirtualMemory(NtCurrentProcess(), &Base, &Size, MEM_RELEASE);
}

/* The state and protection of the page at Address, as VirtualQuery shows them */
static
ULONG
PageProtect(PUCHAR Address, PULONG State)
{
    MEMORY_BASIC_INFORMATION Info;
    SIZE_T Length;

    RtlZeroMemory(&Info, sizeof(Info));
    Length = 0;
    NtQueryVirtualMemory(NtCurrentProcess(), Address, MemoryBasicInformation, &Info, sizeof(Info), &Length);
    *State = Info.State;
    return Info.Protect;
}

/* A range [last page of A, first page of B] with A and B in neighbouring 64 KB blocks, every pair of kinds */
static
void
TestRefusedRanges(void)
{
    static const ULONG NewProtect[] = { PAGE_READONLY, PAGE_NOACCESS };
    PUCHAR Hole;
    int a, b;
    ULONG p, i;

    Hole = FindHole(3 * VIEW_PAGES_SIZE);
    if (!Hole)
    {
        skip("No free address range\n");
        return;
    }
    /* The block after the hole's first block is the one the pair uses; the hole is 3 blocks so both fit */
    Hole = (PUCHAR)(((ULONG_PTR)Hole + VIEW_PAGES_SIZE - 1) & ~(ULONG_PTR)(VIEW_PAGES_SIZE - 1));

    for (a = 0; a < K_MAX; a++)
    {
        for (b = 0; b < K_MAX; b++)
        {
            PUCHAR A = Hole;
            PUCHAR B = Hole + VIEW_PAGES_SIZE;
            ULONG StateA, StateB, ProtA, ProtB;

            if (!MakeRegion(a, A))
                continue;
            if (!MakeRegion(b, B))
            {
                DropRegion(a, A);
                continue;
            }
            ProtA = PageProtect(B - PAGE_SIZE, &StateA);
            ProtB = PageProtect(B, &StateB);

            for (p = 0; p < RTL_NUMBER_OF(NewProtect); p++)
            {
                for (i = 0; i < RTL_NUMBER_OF(Patterns); i++)
                {
                    PVOID Address = B - PAGE_SIZE;
                    SIZE_T Size = 2 * PAGE_SIZE;
                    ULONG Old = Patterns[i];
                    ULONG State, Prot;
                    NTSTATUS Status;

                    Status = NtProtectVirtualMemory(NtCurrentProcess(), &Address, &Size, NewProtect[p], &Old);
                    ok(Status == STATUS_CONFLICTING_ADDRESSES,
                       "%s>%s prot 0x%lx: status 0x%lx\n", KindName[a], KindName[b], NewProtect[p], Status);
                    ok(Old == PAGE_NOACCESS,
                       "%s>%s prot 0x%lx pattern 0x%lx: old protection 0x%lx, expected 0x%x\n",
                       KindName[a], KindName[b], NewProtect[p], Patterns[i], Old, PAGE_NOACCESS);

                    /* nothing changed */
                    Prot = PageProtect(B - PAGE_SIZE, &State);
                    ok(State == StateA && Prot == ProtA, "%s>%s: first page changed 0x%lx/0x%lx\n",
                       KindName[a], KindName[b], State, Prot);
                    Prot = PageProtect(B, &State);
                    ok(State == StateB && Prot == ProtB, "%s>%s: second page changed 0x%lx/0x%lx\n",
                       KindName[a], KindName[b], State, Prot);
                }
            }
            DropRegion(b, B);
            DropRegion(a, A);
        }
    }
}

/* A refusal that was not measured on Windows: the output is either left as the caller had it or is a value
 * the size of a protection constant, never a piece of a kernel address */
static
BOOLEAN
IsDefinedOutput(ULONG Old, ULONG Pattern)
{
    return Old == Pattern || Old <= 0xFFF;
}

/* Refusals that were not measured on Windows */
static
void
TestOtherRefusals(void)
{
    PVOID Base = NULL;
    SIZE_T Size = VIEW_PAGES_SIZE, RegionSize;
    ULONG i, Old;
    NTSTATUS Status;
    PVOID Address;

    /* reserved but not committed memory */
    Status = NtAllocateVirtualMemory(NtCurrentProcess(), &Base, 0, &Size, MEM_RESERVE, PAGE_READWRITE);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    for (i = 0; i < RTL_NUMBER_OF(Patterns); i++)
    {
        Address = Base;
        RegionSize = PAGE_SIZE;
        Old = Patterns[i];
        Status = NtProtectVirtualMemory(NtCurrentProcess(), &Address, &RegionSize, PAGE_READONLY, &Old);
        ok(!NT_SUCCESS(Status), "Protecting reserved memory returned 0x%lx\n", Status);
        ok(IsDefinedOutput(Old, Patterns[i]), "reserved page, pattern 0x%lx: old protection 0x%lx\n", Patterns[i], Old);
    }

    /* a protection that the process cannot give a page of private memory */
    Status = NtAllocateVirtualMemory(NtCurrentProcess(), &Base, 0, &Size, MEM_COMMIT, PAGE_READWRITE);
    ok_ntstatus(Status, STATUS_SUCCESS);
    for (i = 0; i < RTL_NUMBER_OF(Patterns); i++)
    {
        Address = Base;
        RegionSize = PAGE_SIZE;
        Old = Patterns[i];
        Status = NtProtectVirtualMemory(NtCurrentProcess(), &Address, &RegionSize, PAGE_WRITECOPY, &Old);
        ok(!NT_SUCCESS(Status), "Write-copy on private memory returned 0x%lx\n", Status);
        ok(IsDefinedOutput(Old, Patterns[i]), "write-copy, pattern 0x%lx: old protection 0x%lx\n", Patterns[i], Old);
    }

    /* and a change that works reports the real old protection */
    Address = Base;
    RegionSize = PAGE_SIZE;
    Old = 0xDEADBEEF;
    Status = NtProtectVirtualMemory(NtCurrentProcess(), &Address, &RegionSize, PAGE_READONLY, &Old);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_hex(Old, PAGE_READWRITE);

    RegionSize = 0;
    NtFreeVirtualMemory(NtCurrentProcess(), &Base, &RegionSize, MEM_RELEASE);
}

/* The calls that are refused before the range is looked at */
static
void
TestEarlyRefusals(void)
{
    SYSTEM_BASIC_INFORMATION Basic;
    ULONG_PTR Wow64 = 0;
    PVOID Base = NULL;
    SIZE_T Size = PAGE_SIZE;
    ULONG Old;
    NTSTATUS Status;

    Status = NtQuerySystemInformation(SystemBasicInformation, &Basic, sizeof(Basic), NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    NtQueryInformationProcess(NtCurrentProcess(), ProcessWow64Information, &Wow64, sizeof(Wow64), NULL);

    /*
     * A zero length is refused before the range is looked at (measured on a page of private memory): a 64-bit
     * caller's output is not written, a 32-bit caller's is set to 0
     */
    Base = NULL;
    Size = PAGE_SIZE;
    Status = NtAllocateVirtualMemory(NtCurrentProcess(), &Base, 0, &Size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        PVOID Page = Base;

        Size = 0;
        Old = 0xDEADBEEF;
        Status = NtProtectVirtualMemory(NtCurrentProcess(), &Base, &Size, PAGE_READONLY, &Old);
        ok_ntstatus(Status, STATUS_INVALID_PARAMETER_3);
#ifdef _WIN64
        ok_hex(Old, 0xDEADBEEF);
#else
        if (Wow64)
            ok_hex(Old, 0);
#endif
        Size = 0;
        NtFreeVirtualMemory(NtCurrentProcess(), &Page, &Size, MEM_RELEASE);
    }

#ifdef _WIN64
    /* a base above the highest user address, measured on a 64-bit caller: invalid parameter, output not written */
    Base = (PUCHAR)Basic.MaximumUserModeAddress + 1;
    Size = PAGE_SIZE;
    Old = 0xDEADBEEF;
    Status = NtProtectVirtualMemory(NtCurrentProcess(), &Base, &Size, PAGE_READONLY, &Old);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER_2);
    ok_hex(Old, 0xDEADBEEF);
#else
    if (Wow64)
    {
        /* A 32-bit caller on 64-bit: the first address above its range is refused, and PAGE_NOACCESS is written
         * (the status is not checked: it is not the same on every Windows that was measured) */
        Base = (PUCHAR)Basic.MaximumUserModeAddress + 1;
        Size = PAGE_SIZE;
        Old = 0xDEADBEEF;
        Status = NtProtectVirtualMemory(NtCurrentProcess(), &Base, &Size, PAGE_READONLY, &Old);
        ok(!NT_SUCCESS(Status), "Protecting above the highest address returned 0x%lx\n", Status);
        ok_hex(Old, PAGE_NOACCESS);
    }
#endif
}

START_TEST(NtProtectOldProtection)
{
    TestRefusedRanges();
    TestOtherRefusals();
    TestEarlyRefusals();
}
