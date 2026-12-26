/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     HeapValidate of pointers that are no block of the heap, and of the blocks of a fragmented heap
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/* HeapValidate may fault instead of returning, with the heap locked, and the process then never ends:
   every call is made in a thread that is given a time, and the pointers are of heaps of this test
   (the process heap only at the very end) */

#include "precomp.h"

#define BLOCKS 3000

typedef struct _CHECK
{
    HANDLE Heap;
    const void *Block;
    BOOL Result;
    DWORD Error;
} CHECK;

/* the last error before each call: it is left as it was unless the pointer has no readable header */
#define UNCHANGED 0xdeadbeef

static DWORD WINAPI
Validate(PVOID Param)
{
    CHECK *Check = Param;

    SetLastError(UNCHANGED);
    Check->Result = HeapValidate(Check->Heap, 0, Check->Block);
    Check->Error = GetLastError();
    return 0;
}

static void
RunWithin(LPTHREAD_START_ROUTINE Routine, PVOID Param, const char *What, int Line)
{
    HANDLE Thread = CreateThread(NULL, 0, Routine, Param, 0, NULL);

    ok(Thread != NULL, "CreateThread failed (%lu)\n", GetLastError());
    if (!Thread)
        return;
    if (WaitForSingleObject(Thread, 20000) != WAIT_OBJECT_0)
    {
        ok_(__FILE__, Line)(0, "%s: HeapValidate did not return\n", What);
        TerminateProcess(GetCurrentProcess(), 1);
    }
    CloseHandle(Thread);
}

static void
CheckPointer(HANDLE Heap, const void *Block, BOOL Expected, DWORD Error, const char *What, int Line)
{
    CHECK Check = { Heap, Block, !Expected };

    RunWithin(Validate, &Check, What, Line);
    ok_(__FILE__, Line)(!Check.Result == !Expected, "%s (%p): HeapValidate returned %d\n", What, Block, Check.Result);
    if (Error)
        ok_(__FILE__, Line)(Check.Error == Error, "%s (%p): last error %lu\n", What, Block, Check.Error);
}

#define CHECK_POINTER(heap, block, expected) CheckPointer(heap, block, expected, UNCHANGED, #block, __LINE__)
/* nothing readable where the header of the block would be */
#define CHECK_UNREADABLE(heap, block) CheckPointer(heap, block, FALSE, ERROR_NOACCESS, #block, __LINE__)
/* refused, the last error depending on what happens to lie in front of the pointer */
#define CHECK_FOREIGN(heap, block) CheckPointer(heap, block, FALSE, 0, #block, __LINE__)

/* Blocks of many sizes, a third of them freed again: every block in use validates and no freed one does */
static DWORD WINAPI
ValidateMany(PVOID Param)
{
    static PUCHAR Block[BLOCKS];
    HANDLE Heap = Param;
    ULONG i, Refused = 0, Accepted = 0;
    SIZE_T Size;

    for (i = 0; i < BLOCKS; i++)
    {
        Size = (i % 7) ? (i * 37) % 600 : 3000 + (i * 101) % 20000;
        Block[i] = HeapAlloc(Heap, 0, Size);
        ok(Block[i] != NULL, "HeapAlloc of %Iu failed\n", Size);
        if (!Block[i])
            return 0;
        memset(Block[i], (i % 3) + 1, Size);
    }
    /* some of them grown or shrunk where they are, or moved */
    for (i = 0; i < BLOCKS; i += 5)
    {
        PUCHAR Moved = HeapReAlloc(Heap, 0, Block[i], (i * 53) % 900);

        ok(Moved != NULL, "HeapReAlloc failed\n");
        if (Moved)
            Block[i] = Moved;
    }
    for (i = 0; i < BLOCKS; i += 3)
        HeapFree(Heap, 0, Block[i]);
    /* a long run in one piece, which the heap may give back to the system */
    for (i = BLOCKS / 2; i < BLOCKS; i++)
    {
        if (i % 3)
            HeapFree(Heap, 0, Block[i]);
    }

    for (i = 0; i < BLOCKS; i++)
    {
        BOOL InUse = (i % 3) && i < BLOCKS / 2;

        if (HeapValidate(Heap, 0, Block[i]))
            Accepted += !InUse;
        else
            Refused += InUse;
    }
    ok(Refused == 0, "%lu blocks in use did not validate\n", Refused);
    ok(Accepted == 0, "%lu freed blocks validated\n", Accepted);
    ok(HeapValidate(Heap, 0, NULL), "the heap does not validate\n");
    return 0;
}

/* A block overrun by the size of a header is still a block, and the one whose header took the bytes is not */
static void
CheckOverrun(UCHAR Fill)
{
    const SIZE_T Header = 2 * sizeof(PVOID);
    PUCHAR First, Second, Third;
    HANDLE Heap;

    Heap = HeapCreate(0, 0, 0);
    ok(Heap != NULL, "HeapCreate failed (%lu)\n", GetLastError());
    if (!Heap)
        return;
    First = HeapAlloc(Heap, 0, 64);
    Second = HeapAlloc(Heap, 0, 64);
    Third = HeapAlloc(Heap, 0, 64);
    if (!First || Second != First + 64 + Header || Third != Second + 64 + Header)
    {
        skip("the blocks did not come out next to each other\n");
        HeapDestroy(Heap);
        return;
    }

    FillMemory(First + 64, Header, Fill);
    CHECK_POINTER(Heap, First, TRUE);
    CHECK_POINTER(Heap, Second, FALSE);
    CHECK_POINTER(Heap, Third, TRUE);
    /* the damaged header is not read by this */
    ok(HeapDestroy(Heap), "HeapDestroy failed (%lu)\n", GetLastError());
}

/* Changes the size in the header of a block, in units of two pointers, and the check byte with it: eight bytes
   in front of the block are the size, the flags and the check byte. Calling it again undoes the change */
static void
ChangeSize(PUCHAR Block, USHORT Old, USHORT New)
{
    PUCHAR Header = Block - 8;
    USHORT Delta = Old ^ New;

    Header[0] ^= LOBYTE(Delta);
    Header[1] ^= HIBYTE(Delta);
    Header[3] ^= LOBYTE(Delta) ^ HIBYTE(Delta);
}

/* A block whose header gives another size, while the header before it still agrees, is taken for a block unless
   a pattern behind it has to be found */
static void
CheckWrongSize(ULONG Flags, USHORT Size, BOOL Expected, DWORD Error)
{
    PUCHAR First, Second;
    USHORT Right;
    HANDLE Heap;

    Heap = RtlCreateHeap(HEAP_GROWABLE | Flags, NULL, 0x10000, 0x1000, NULL, NULL);
    ok(Heap != NULL, "RtlCreateHeap failed\n");
    if (!Heap)
        return;
    First = HeapAlloc(Heap, 0, 64);
    Second = HeapAlloc(Heap, 0, 64);
    if (!First || Second <= First)
    {
        skip("the blocks did not come out next to each other\n");
        RtlDestroyHeap(Heap);
        return;
    }

    Right = (USHORT)((Second - First) / (2 * sizeof(PVOID)));
    ChangeSize(First, Right, Size);
    CheckPointer(Heap, First, Expected, Error, "a block with a wrong size", __LINE__);
    ChangeSize(First, Right, Size);
    CHECK_POINTER(Heap, First, TRUE);
    RtlDestroyHeap(Heap);
}

/* A freed block that was joined with free blocks on both sides does not validate, nor do they */
static void
CheckJoined(HANDLE Heap)
{
    PUCHAR First = HeapAlloc(Heap, 0, 64), Second = HeapAlloc(Heap, 0, 64);
    PUCHAR Third = HeapAlloc(Heap, 0, 64), Fourth = HeapAlloc(Heap, 0, 64);

    ok(First && Second && Third && Fourth, "HeapAlloc failed\n");
    HeapFree(Heap, 0, First);
    HeapFree(Heap, 0, Third);
    HeapFree(Heap, 0, Second);
    CHECK_POINTER(Heap, First, FALSE);
    CHECK_POINTER(Heap, Second, FALSE);
    CHECK_POINTER(Heap, Third, FALSE);
    CHECK_POINTER(Heap, Fourth, TRUE);
    ok(HeapValidate(Heap, 0, NULL), "the heap does not validate\n");
}

#define LAST_HEAP 0x10000

/* A heap of fixed size: a small block, and one that takes the rest of it */
static HANDLE
CreateFilledHeap(ULONG Flags, SIZE_T Threshold, SIZE_T Size, PUCHAR *First, PUCHAR *Last)
{
    RTL_HEAP_PARAMETERS Parameters = { sizeof(Parameters) };
    HANDLE Heap;

    Parameters.DeCommitFreeBlockThreshold = Threshold;
    Parameters.DeCommitTotalFreeThreshold = Threshold;
    Heap = RtlCreateHeap(Flags, NULL, LAST_HEAP, LAST_HEAP, NULL, &Parameters);
    if (!Heap)
        return NULL;
    *First = HeapAlloc(Heap, 0, 64);
    *Last = HeapAlloc(Heap, 0, Size);
    return Heap;
}

/* The last block of a heap is freed and joined with the free block before it, and the joined block may then be given
   back to the system except for its first page. The exit code is 0 if the pointer of the freed block does not
   validate, 1 if it does, and another one if the heap did not come out as intended. It is done in a process of its
   own, as a validation that reads what is no longer committed faults with the heap locked */
static UINT
FreedLastBlock(ULONG Flags, BOOL Decommit)
{
    SIZE_T Threshold = Decommit ? 0x1000 : 16 * LAST_HEAP;
    SIZE_T Low = 0, High = LAST_HEAP;
    MEMORY_BASIC_INFORMATION Info;
    PUCHAR First, Last;
    HANDLE Heap;

    /* the largest size that fits, found in heaps of their own */
    while (Low + 1 < High)
    {
        SIZE_T Middle = (Low + High) / 2;

        Heap = CreateFilledHeap(Flags, 16 * LAST_HEAP, Middle, &First, &Last);
        if (!Heap)
            return 2;
        if (Last)
            Low = Middle;
        else
            High = Middle;
        RtlDestroyHeap(Heap);
    }

    Heap = CreateFilledHeap(Flags, Threshold, Low, &First, &Last);
    if (!Heap || !First || !Last || Last + Low + 0x100 < (PUCHAR)Heap + LAST_HEAP)
        return 3;
    if (!HeapValidate(Heap, 0, Last))
        return 4;
    HeapFree(Heap, 0, First);
    HeapFree(Heap, 0, Last);
    if (Decommit)
    {
        if (!VirtualQuery((PUCHAR)Heap + LAST_HEAP / 2, &Info, sizeof(Info)) || Info.State == MEM_COMMIT)
            return 5;
        if (!VirtualQuery(Last - 1, &Info, sizeof(Info)) || Info.State != MEM_COMMIT)
            return 6;
    }
    SetLastError(UNCHANGED);
    if (HeapValidate(Heap, 0, Last))
        return 1;
    return GetLastError() == UNCHANGED ? 0 : 7;
}

enum
{
    GUARD_OUTSIDE_HEAP,
    GUARD_INSIDE_BLOCK,
    GUARD_BLOCK_HEADER
};

/* HeapValidate of a pointer whose header is on a guard page is FALSE, with that status as the last error. In the
   heap the guard is consumed. Outside the heap ReactOS leaves it armed, as the page can be the guard of a stack;
   Windows consumes it there too. The exit code is 0 if it is so; an exception that is not handled ends the
   process */
static UINT
GuardPageCase(int Case)
{
    const SIZE_T Unit = 2 * sizeof(PVOID);
    MEMORY_BASIC_INFORMATION Info;
    HANDLE Heap = HeapCreate(0, 0, 0);
    PUCHAR Block, Pointer = NULL, Page = NULL;
    DWORD Old, Protect = PAGE_READWRITE;

    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (!Heap)
        return 2;
    if (Case == GUARD_OUTSIDE_HEAP)
    {
        Page = VirtualAlloc(NULL, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        Pointer = Page + Unit;
    }
    else if (Case == GUARD_INSIDE_BLOCK)
    {
        Block = HeapAlloc(Heap, HEAP_ZERO_MEMORY, 0x4000);
        if (Block)
        {
            Page = (PUCHAR)(((ULONG_PTR)Block + 0x1fff) & ~(ULONG_PTR)0xfff);
            Pointer = Page + Unit;
        }
    }
    else
    {
        /* the second block is on another page than the start of the first */
        if (!HeapAlloc(Heap, 0, 0x2000))
            return 2;
        Pointer = HeapAlloc(Heap, 0, 64);
        if (!Pointer || !HeapAlloc(Heap, 0, 64) || !HeapValidate(Heap, 0, Pointer))
            return 2;
        Page = (PUCHAR)((ULONG_PTR)(Pointer - Unit) & ~(ULONG_PTR)0xfff);
    }
    if (!Page || !VirtualProtect(Page, 0x1000, PAGE_READWRITE | PAGE_GUARD, &Old))
        return 3;

    SetLastError(UNCHANGED);
    if (HeapValidate(Heap, 0, Pointer))
        return 1;
    if (GetLastError() != (DWORD)STATUS_GUARD_PAGE_VIOLATION)
        return 4;
    if (Case == GUARD_OUTSIDE_HEAP && is_reactos())
        Protect |= PAGE_GUARD;
    if (!VirtualQuery(Page, &Info, sizeof(Info)) || Info.Protect != Protect)
        return 5;
    return 0;
}

enum
{
    LAYOUT_SIZE_INTO_UNCOMMITTED,
    LAYOUT_BLOCK_OVER_HOLE
};

/* Tail checking and a block whose header gives a wrong size. Where the pattern would be in memory that is not
   committed, the block is refused as unreadable. A block that reaches over a part that is no longer committed
   validates when the bytes at its end are a pattern. The exit code is 0 if it is so */
static UINT
LayoutCase(int Case)
{
    const SIZE_T Unit = 2 * sizeof(PVOID);
    RTL_HEAP_PARAMETERS Parameters = { sizeof(Parameters) };
    MEMORY_BASIC_INFORMATION Info;
    SIZE_T Size, Middle;
    PUCHAR First, Second, Third, End;
    USHORT Right, Wrong;
    HANDLE Heap;

    if (Case == LAYOUT_SIZE_INTO_UNCOMMITTED)
    {
        Heap = RtlCreateHeap(HEAP_GROWABLE | HEAP_TAIL_CHECKING_ENABLED, NULL, 0x100000, 0x1000, NULL, NULL);
        Middle = 64;
    }
    else
    {
        Parameters.DeCommitFreeBlockThreshold = 0x1000;
        Parameters.DeCommitTotalFreeThreshold = 0x1000;
        Heap = RtlCreateHeap(HEAP_GROWABLE | HEAP_TAIL_CHECKING_ENABLED, NULL, 0x40000, 0x10000,
                             NULL, &Parameters);
        Middle = 0x8000;
    }
    if (!Heap)
        return 2;
    First = HeapAlloc(Heap, 0, 64);
    Second = HeapAlloc(Heap, 0, Middle);
    Third = HeapAlloc(Heap, 0, 64);
    if (!First || Second <= First || Third <= Second)
        return 3;
    Right = (USHORT)((Second - First) / Unit);

    if (Case == LAYOUT_SIZE_INTO_UNCOMMITTED)
    {
        for (End = First; VirtualQuery(End, &Info, sizeof(Info)) && Info.State == MEM_COMMIT;)
            End = (PUCHAR)Info.BaseAddress + Info.RegionSize;
        Size = (End + 0x400 - First) / Unit;
    }
    else
    {
        HeapFree(Heap, 0, Second);
        Size = (Third - First) / Unit;
    }
    Wrong = (USHORT)Size;
    ChangeSize(First, Right, Wrong);

    SetLastError(UNCHANGED);
    if (Case == LAYOUT_SIZE_INTO_UNCOMMITTED)
    {
        if (HeapValidate(Heap, 0, First))
            return 1;
        return GetLastError() == ERROR_NOACCESS ? 0 : 4;
    }
    return HeapValidate(Heap, 0, First) ? 0 : 1;
}

enum
{
    BIG_RIGHT_HEADER_AND_PATTERN,
    BIG_COMMIT_SIZE_TOO_LARGE,
    BIG_COMMIT_SIZE_TOO_SMALL,
    BIG_NO_ROOM_FOR_PATTERN
};

/* A block with an allocation of its own, whose header says that it has a pattern behind it: the pattern is
   compared only where the header agrees with the allocation. The offsets are those of the ReactOS header. The
   exit code is 0 if the block, and the heap, validate or are refused as intended */
static UINT
BigBlockCase(int Case)
{
    const SIZE_T Size = 0x400000;
    HANDLE Heap = HeapCreate(0, 0, 0);
    PUCHAR Block;
    SIZE_T *CommitSize;
    USHORT *UnusedBytes;
    BOOL Expected = (Case == BIG_RIGHT_HEADER_AND_PATTERN);
    MEMORY_BASIC_INFORMATION Info;

    if (!Heap)
        return 2;
    Block = HeapAlloc(Heap, 0, Size);
    if (!Block || !HeapValidate(Heap, 0, Block) || !HeapValidate(Heap, 0, NULL))
        return 3;
    CommitSize = (SIZE_T *)(Block - 2 * sizeof(PVOID)) - 2;
    UnusedBytes = (USHORT *)(Block - 8);
    if (*CommitSize < Size || *CommitSize - *UnusedBytes != Size)
        return 4;

    /* the flag, and the bytes it stands for */
    Block[-6] |= 0x04;
    FillMemory(Block + Size, 2 * sizeof(PVOID), 0xab);
    if (Case == BIG_COMMIT_SIZE_TOO_LARGE)
        *CommitSize += 0x100000;
    else if (Case == BIG_COMMIT_SIZE_TOO_SMALL)
        *CommitSize -= 0x1000;
    else if (Case == BIG_NO_ROOM_FOR_PATTERN)
    {
        /* the unused bytes are the header's alone */
        if (!VirtualQuery(Block, &Info, sizeof(Info)))
            return 7;
        *UnusedBytes = (USHORT)(Block - (PUCHAR)Info.AllocationBase);
    }

    SetLastError(UNCHANGED);
    if (!HeapValidate(Heap, 0, Block) != !Expected)
        return 1;
    if (GetLastError() != UNCHANGED)
        return 5;
    if (!HeapValidate(Heap, 0, NULL) != !Expected)
        return 6;
    return 0;
}

/* Runs a case of this test in a process of its own and checks that it ended with 0 */
static void
CheckInChild(const char *Program, const char *Parameters, int Line)
{
    STARTUPINFOA Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    char Command[MAX_PATH + 80];
    DWORD Exit = 0xdead;

    sprintf(Command, "\"%s\" RtlValidateHeap %s", Program, Parameters);
    if (!CreateProcessA(NULL, Command, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Process))
    {
        ok_(__FILE__, Line)(0, "CreateProcessA failed (%lu)\n", GetLastError());
        return;
    }
    if (WaitForSingleObject(Process.hProcess, 20000) != WAIT_OBJECT_0)
    {
        TerminateProcess(Process.hProcess, 0xbad);
        WaitForSingleObject(Process.hProcess, 10000);
    }
    GetExitCodeProcess(Process.hProcess, &Exit);
    ok_(__FILE__, Line)(Exit == 0, "%s: the process ended with %#lx\n", Parameters, Exit);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
}

/* freed last block: heap flags and whether the block was decommitted */
static void
CheckFreedLastBlock(const char *Program, ULONG Flags, BOOL Decommit)
{
    char Parameters[32];

    sprintf(Parameters, "%lx %d", Flags, Decommit);
    CheckInChild(Program, Parameters, __LINE__);
}

static void
CheckCase(const char *Program, const char *Name, int Case)
{
    char Parameters[32];

    sprintf(Parameters, "%s %d", Name, Case);
    CheckInChild(Program, Parameters, __LINE__);
}

START_TEST(RtlValidateHeap)
{
    static DECLSPEC_ALIGN(16) UCHAR Static[64];
    HANDLE Heap = HeapCreate(0, 0, 0), Other = HeapCreate(0, 0, 0), Small = HeapCreate(0, 0x1000, 0x100000);
    PUCHAR Memory, Zeroed, Filled, First, Second, Third, Large, Elsewhere, InSmall;
    HANDLE Joined = HeapCreate(0, 0, 0), Tail, TailJoined;
    char **Arguments;

    if (winetest_get_mainargs(&Arguments) >= 4)
    {
        if (!strcmp(Arguments[2], "guard"))
            ExitProcess(GuardPageCase(atoi(Arguments[3])));
        if (!strcmp(Arguments[2], "layout"))
            ExitProcess(LayoutCase(atoi(Arguments[3])));
        if (!strcmp(Arguments[2], "big"))
            ExitProcess(BigBlockCase(atoi(Arguments[3])));
        ExitProcess(FreedLastBlock(strtoul(Arguments[2], NULL, 16), atoi(Arguments[3])));
    }

    ok(Heap && Other && Small, "HeapCreate failed (%lu)\n", GetLastError());
    Memory = VirtualAlloc(NULL, 0x2000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    ok(Memory != NULL, "VirtualAlloc failed (%lu)\n", GetLastError());

    /* memory that is not the heap's, with nothing readable in front of it and with zeroes there */
    CHECK_FOREIGN(Heap, Memory);
    CHECK_POINTER(Heap, Memory + 0x1000, FALSE);
    CHECK_POINTER(Heap, Static + 32, FALSE);

    Zeroed = HeapAlloc(Heap, HEAP_ZERO_MEMORY, 256);
    CHECK_POINTER(Heap, Zeroed, TRUE);
    CHECK_POINTER(Heap, Zeroed + 32, FALSE);
    CHECK_POINTER(Heap, Zeroed + 1, FALSE);

    Filled = HeapAlloc(Heap, 0, 256);
    memset(Filled, 1, 256);
    CHECK_POINTER(Heap, Filled + 64, FALSE);

    Elsewhere = HeapAlloc(Other, 0, 64);
    CHECK_POINTER(Heap, Elsewhere, FALSE);

    First = HeapAlloc(Heap, 0, 64);
    Second = HeapAlloc(Heap, 0, 64);
    Third = HeapAlloc(Heap, 0, 64);
    HeapFree(Heap, 0, Second);
    CHECK_POINTER(Heap, Second, FALSE);
    HeapFree(Heap, 0, First);
    CHECK_POINTER(Heap, First, FALSE);
    CHECK_POINTER(Heap, Second, FALSE);
    CHECK_POINTER(Heap, Third, TRUE);

    /* a block with an allocation of its own */
    Large = HeapAlloc(Heap, HEAP_ZERO_MEMORY, 0x400000);
    ok(Large != NULL, "HeapAlloc failed\n");
    CHECK_POINTER(Heap, Large, TRUE);
    CHECK_POINTER(Heap, Large + 0x10000, FALSE);
    HeapFree(Heap, 0, Large);
    CHECK_UNREADABLE(Heap, Large);

    /* a part of the heap's reservation that is not committed */
    InSmall = HeapAlloc(Small, 0, 100);
    CHECK_POINTER(Small, InSmall, TRUE);
    CHECK_UNREADABLE(Small, InSmall + 0x80000);

    RunWithin(ValidateMany, Other, "the fragmented heap", __LINE__);
    CheckJoined(Joined);
    HeapDestroy(Joined);

    /* the same with a pattern behind every block, which is compared too */
    Tail = RtlCreateHeap(HEAP_GROWABLE | HEAP_TAIL_CHECKING_ENABLED, NULL, 0, 0, NULL, NULL);
    TailJoined = RtlCreateHeap(HEAP_GROWABLE | HEAP_TAIL_CHECKING_ENABLED, NULL, 0, 0, NULL, NULL);
    ok(Tail && TailJoined, "RtlCreateHeap failed\n");
    RunWithin(ValidateMany, Tail, "the fragmented heap with tail checking", __LINE__);
    CheckJoined(TailJoined);
    RtlDestroyHeap(Tail);
    RtlDestroyHeap(TailJoined);

    CheckFreedLastBlock(Arguments[0], 0, FALSE);
    CheckFreedLastBlock(Arguments[0], 0, TRUE);
    CheckFreedLastBlock(Arguments[0], HEAP_TAIL_CHECKING_ENABLED, FALSE);
    CheckFreedLastBlock(Arguments[0], HEAP_TAIL_CHECKING_ENABLED, TRUE);

    CheckCase(Arguments[0], "guard", GUARD_OUTSIDE_HEAP);
    CheckCase(Arguments[0], "guard", GUARD_INSIDE_BLOCK);
    CheckCase(Arguments[0], "guard", GUARD_BLOCK_HEADER);

    CheckCase(Arguments[0], "layout", LAYOUT_SIZE_INTO_UNCOMMITTED);
    CheckCase(Arguments[0], "layout", LAYOUT_BLOCK_OVER_HOLE);

    /* the header of such a block is not the same elsewhere */
    if (is_reactos())
    {
        CheckCase(Arguments[0], "big", BIG_RIGHT_HEADER_AND_PATTERN);
        CheckCase(Arguments[0], "big", BIG_COMMIT_SIZE_TOO_LARGE);
        CheckCase(Arguments[0], "big", BIG_COMMIT_SIZE_TOO_SMALL);
        CheckCase(Arguments[0], "big", BIG_NO_ROOM_FOR_PATTERN);
    }

    CheckOverrun('A');
    CheckOverrun(0);

    /* none, one unit, and more than the heap has */
    CheckWrongSize(0, 0, TRUE, UNCHANGED);
    CheckWrongSize(0, 1, TRUE, UNCHANGED);
    CheckWrongSize(0, 0xfff0, TRUE, UNCHANGED);
    CheckWrongSize(HEAP_TAIL_CHECKING_ENABLED, 1, FALSE, UNCHANGED);
    /* the pattern of such a block would be behind the end of the heap */
    CheckWrongSize(HEAP_TAIL_CHECKING_ENABLED, 0xfff0, FALSE, ERROR_NOACCESS);

    CHECK_FOREIGN(GetProcessHeap(), Memory);

    VirtualFree(Memory, 0, MEM_RELEASE);
    HeapDestroy(Small);
    HeapDestroy(Other);
    HeapDestroy(Heap);
}
