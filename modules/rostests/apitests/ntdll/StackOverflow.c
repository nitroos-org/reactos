/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Test for stack overflow
 * PROGRAMMER:      Jérôme Gardou
 */

#include "precomp.h"

#include <pseh/pseh2.h>

#ifdef _MSC_VER
#pragma warning(disable : 4717) // disable warning about recursive function
#elif defined(__GNUC__) && (__GNUC__ >= 12)
#pragma GCC diagnostic ignored "-Winfinite-recursion"
#endif

static int iteration = 0;
static PVOID StackAllocationBase;
static PVOID LastStackAllocation;
static ULONG StackSize;

/* The recursion does not call ok(): with WINETEST_REPORT_SUCCESS (T1 sets it)
 * the overflow can hit in the C runtime's output code with the stdout lock
 * held, and a thread that ends that way keeps the lock and hangs the process
 * at exit (StackOverflowThread, 170 s). The first failed check is recorded
 * and reported after the unwind, in check_recursion(). Add no output to the
 * recursion. Line numbers below are kept (the test DB keys on them).
 * amd64: where the last frame lands depends on the stack the deepest callee
 * of the recursion needs, which the ok() calls used to set: base + 4 pages on
 * ReactOS with them, base + 2 without. Windows 10 gives 4 pages either way,
 * Windows 7 gives 3 or 4. The tested ReactOS lands lower than Windows, so
 * check below takes 2 to 4 pages. */


static void record_recursion(NTSTATUS Status, PMEMORY_BASIC_INFORMATION Info, PVOID Address);
static void check_recursion(void);

static
void
infinite_recursive(void)
{
    MEMORY_BASIC_INFORMATION MemoryBasicInfo;
    NTSTATUS Status;
    char Buffer[0x500];

    sprintf(Buffer, "Iteration %d.\n", iteration++);

    Status = NtQueryVirtualMemory(
        NtCurrentProcess(),
        &Buffer[0],
        MemoryBasicInformation,
        &MemoryBasicInfo,
        sizeof(MemoryBasicInfo),
        NULL);
    record_recursion(Status, &MemoryBasicInfo, &Buffer[0]);

    LastStackAllocation = &Buffer[-0x500];

    infinite_recursive();
}

static BOOLEAN RunsInThread;

START_TEST(StackOverflow)
{
    NTSTATUS Status;
    MEMORY_BASIC_INFORMATION MemoryBasicInfo;
    BOOL Wow64 = FALSE, ThreeCommitted;

    /* Get the base of the stack */
    Status = NtQueryVirtualMemory(
        NtCurrentProcess(),
        &Status,
        MemoryBasicInformation,
        &MemoryBasicInfo,
        sizeof(MemoryBasicInfo),
        NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    StackAllocationBase = MemoryBasicInfo.AllocationBase;
    trace("Stack allocation base is %p.\n", StackAllocationBase);
    StackSize = MemoryBasicInfo.RegionSize;

    /* Check TEB attributes */
    ok_ptr(NtCurrentTeb()->DeallocationStack, StackAllocationBase);
    ok_ptr(NtCurrentTeb()->NtTib.StackBase, (PVOID)((ULONG_PTR)MemoryBasicInfo.BaseAddress + MemoryBasicInfo.RegionSize));
    /* The main thread starts with three committed pages and StackLimit at their base: on 64-bit Windows for a
     * 64-bit and for a 32-bit program alike (the 32-bit one has two guard pages below, the 64-bit one three) */
    IsWow64Process(GetCurrentProcess(), &Wow64);
    /* (a thread other than the first has one committed page under WoW64: the old expectation holds for it) */
    ThreeCommitted = (sizeof(PVOID) == 8) || (Wow64 && !RunsInThread);
    if (ThreeCommitted)
        ok_ptr(NtCurrentTeb()->NtTib.StackLimit, (PVOID)((ULONG_PTR)MemoryBasicInfo.BaseAddress - 2 * PAGE_SIZE));
    else
        ok_ptr(NtCurrentTeb()->NtTib.StackLimit, (PVOID)((ULONG_PTR)MemoryBasicInfo.BaseAddress - PAGE_SIZE));
    trace("Guaranteed stack size is %lu.\n", NtCurrentTeb()->GuaranteedStackBytes);

    /* Get its size */
    Status = NtQueryVirtualMemory(
        NtCurrentProcess(),
        StackAllocationBase,
        MemoryBasicInformation,
        &MemoryBasicInfo,
        sizeof(MemoryBasicInfo),
        NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);

    /* This is the complete stack size */
    StackSize += MemoryBasicInfo.RegionSize;
    trace("Stack size is 0x%lx.\n", StackSize);

    trace("Stack limit %p, stack base %p.\n", NtCurrentTeb()->NtTib.StackLimit, NtCurrentTeb()->NtTib.StackBase);

    /* Take a look at what is beyond the stack limit */
    Status = NtQueryVirtualMemory(
        NtCurrentProcess(),
        NtCurrentTeb()->NtTib.StackLimit,
        MemoryBasicInformation,
        &MemoryBasicInfo,
        sizeof(MemoryBasicInfo),
        NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);

    ok_ptr(MemoryBasicInfo.BaseAddress, NtCurrentTeb()->NtTib.StackLimit);
    ok_ptr(MemoryBasicInfo.AllocationBase, StackAllocationBase);
    ok_long(MemoryBasicInfo.AllocationProtect, PAGE_READWRITE);
    ok_long(MemoryBasicInfo.RegionSize, (ThreeCommitted ? 3 : 2) * PAGE_SIZE);
    ok_long(MemoryBasicInfo.State, MEM_COMMIT);
    ok_long(MemoryBasicInfo.Protect, PAGE_READWRITE);
    ok_long(MemoryBasicInfo.Type, MEM_PRIVATE);

    /* Accessing below stack limit is OK, as long as we don't starve the reserved space. */
    _SEH2_TRY
    {
        volatile CHAR* Pointer = (PVOID)((ULONG_PTR)NtCurrentTeb()->NtTib.StackLimit - PAGE_SIZE / 2);
        CHAR Value = *Pointer;
        (void)Value;
        Status = STATUS_SUCCESS;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    ok_ntstatus(Status, STATUS_SUCCESS);

    _SEH2_TRY
    {
        infinite_recursive();
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        trace("Exception after %d iteration.\n", iteration);
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    ok_ntstatus(Status, STATUS_STACK_OVERFLOW); check_recursion();

    /* Windows lets 2 pages between the reserved memory and the smallest possible stack address */
    ok((ULONG_PTR)LastStackAllocation > (ULONG_PTR)StackAllocationBase, "\n");
#ifdef _WIN64
    ok(PAGE_ROUND_DOWN(LastStackAllocation) >= (ULONG_PTR)StackAllocationBase + 2 * PAGE_SIZE && PAGE_ROUND_DOWN(LastStackAllocation) <= (ULONG_PTR)StackAllocationBase + 4 * PAGE_SIZE, "Last stack allocation %p, base %p\n", LastStackAllocation, StackAllocationBase);
#else
    ok_long(PAGE_ROUND_DOWN(LastStackAllocation), (ULONG_PTR)StackAllocationBase + 3 * PAGE_SIZE);
#endif

    /* And in fact, this is the true condition of the stack overflow */
    ok_ptr(NtCurrentTeb()->NtTib.StackLimit, (PVOID)((ULONG_PTR)StackAllocationBase + PAGE_SIZE));

    trace("Stack limit %p, stack base %p.\n", NtCurrentTeb()->NtTib.StackLimit, NtCurrentTeb()->NtTib.StackBase);

    /* Of course, accessing above the stack limit is OK. */
    _SEH2_TRY
    {
        volatile CHAR* Pointer = (PVOID)((ULONG_PTR)NtCurrentTeb()->NtTib.StackLimit + PAGE_SIZE / 2);
        CHAR Value = *Pointer;
        (void)Value;
        Status = STATUS_SUCCESS;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    ok_ntstatus(Status, STATUS_SUCCESS);

    /* But once stack is starved, it's starved. */
    _SEH2_TRY
    {
        volatile CHAR* Pointer = (PVOID)((ULONG_PTR)NtCurrentTeb()->NtTib.StackLimit - PAGE_SIZE / 2);
        CHAR Value = *Pointer;
        (void)Value;
        Status = STATUS_SUCCESS;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        trace("Exception after %d iteration.\n", iteration);
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    ok_ntstatus(Status, STATUS_ACCESS_VIOLATION);
}

/* The same overflow on a thread created with the default stack, the stack of
 * every thread but the first one (a 32-bit thread under WoW64 included) */
static DWORD WINAPI StackOverflowThreadProc(PVOID Parameter)
{
    UNREFERENCED_PARAMETER(Parameter);
    iteration = 0;
    RunsInThread = TRUE;
    func_StackOverflow();
    return 0x50f;
}

START_TEST(StackOverflowThread)
{
    HANDLE Thread;
    DWORD Exit = 0;

    Thread = CreateThread(NULL, 0, StackOverflowThreadProc, NULL, 0, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (!Thread)
        return;
    ok(WaitForSingleObject(Thread, 60000) == WAIT_OBJECT_0, "The thread did not end\n");
    ok(GetExitCodeThread(Thread, &Exit), "GetExitCodeThread failed: %lu\n", GetLastError());
    ok(Exit == 0x50f, "Thread exit code 0x%lx\n", Exit);
    CloseHandle(Thread);
}

/* Deep use of the first thread's stack that does not overflow it: 900 KiB in
 * frames below a page each, so the stack grows one guard page at a time.
 * The test runs in its own process, so this is the first thread's stack. */
static ULONG_PTR DeepTarget;
static ULONG_PTR DeepLowest;

static
ULONG
deep_recursive(ULONG Depth)
{
    volatile CHAR Buffer[0xe00];
    ULONG Sum;

    Buffer[0] = (CHAR)Depth;
    Buffer[sizeof(Buffer) - 1] = (CHAR)Depth;
    DeepLowest = (ULONG_PTR)&Buffer[0];
    if ((ULONG_PTR)&Buffer[0] > DeepTarget)
        Sum = deep_recursive(Depth + 1);
    else
        Sum = Depth;
    return Sum + Buffer[0] - Buffer[sizeof(Buffer) - 1];
}

START_TEST(StackDeepRecursion)
{
    ULONG_PTR Base = (ULONG_PTR)NtCurrentTeb()->NtTib.StackBase;
    ULONG_PTR Reserve = (ULONG_PTR)NtCurrentTeb()->DeallocationStack;
    MEMORY_BASIC_INFORMATION Info;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Depth = 0;

    trace("Stack %p-%p, limit %p\n", (PVOID)Reserve, (PVOID)Base, NtCurrentTeb()->NtTib.StackLimit);
    /* The stack is not committed in full: a guard page is below the limit */
    ok((ULONG_PTR)NtCurrentTeb()->NtTib.StackLimit > Reserve + 2 * PAGE_SIZE, "Stack limit %p, reserve %p\n",
       NtCurrentTeb()->NtTib.StackLimit, (PVOID)Reserve);
    Status = NtQueryVirtualMemory(NtCurrentProcess(), (PUCHAR)NtCurrentTeb()->NtTib.StackLimit - PAGE_SIZE,
                                  MemoryBasicInformation, &Info, sizeof(Info), NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_long(Info.State, MEM_COMMIT);
    ok_long(Info.Protect, PAGE_READWRITE | PAGE_GUARD);
    /* 900 KiB, or all but 64 KiB of a smaller stack */
    if (Base - Reserve < 128 * 1024)
    {
        skip("The stack reserve is 0x%Ix\n", Base - Reserve);
        return;
    }
    DeepTarget = Base - min(900 * 1024, Base - Reserve - 64 * 1024);
    Status = STATUS_SUCCESS;
    _SEH2_TRY
    {
        Depth = deep_recursive(0);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok(Depth > (Base - DeepTarget) / 0x1000, "Depth %lu\n", Depth);
    ok(DeepLowest <= DeepTarget, "Lowest frame %p, target %p\n", (PVOID)DeepLowest, (PVOID)DeepTarget);
    /* The stack grew to the deepest frame and still has a guard page below */
    ok((ULONG_PTR)NtCurrentTeb()->NtTib.StackLimit <= DeepLowest, "Stack limit %p, lowest frame %p\n",
       NtCurrentTeb()->NtTib.StackLimit, (PVOID)DeepLowest);
    ok((ULONG_PTR)NtCurrentTeb()->NtTib.StackLimit > Reserve + 2 * PAGE_SIZE, "Stack limit %p, reserve %p\n",
       NtCurrentTeb()->NtTib.StackLimit, (PVOID)Reserve);
    Status = NtQueryVirtualMemory(NtCurrentProcess(), (PUCHAR)NtCurrentTeb()->NtTib.StackLimit - PAGE_SIZE,
                                  MemoryBasicInformation, &Info, sizeof(Info), NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_long(Info.State, MEM_COMMIT);
    ok_long(Info.Protect, PAGE_READWRITE | PAGE_GUARD);
}

static BOOLEAN RecursionFailed;
static NTSTATUS FailStatus;
static MEMORY_BASIC_INFORMATION FailInfo;
static PVOID FailAddress;
static int FailIteration;

static
void
record_recursion(NTSTATUS Status, PMEMORY_BASIC_INFORMATION Info, PVOID Address)
{
    if (RecursionFailed)
        return;
    if (Status == STATUS_SUCCESS &&
        /* This never changes */
        Info->AllocationBase == StackAllocationBase &&
        /* Stack is committed one page at a time */
        Info->BaseAddress == (PVOID)PAGE_ROUND_DOWN(Address) &&
        /* This is the protection of the memory when it was reserved. */
        Info->AllocationProtect == PAGE_READWRITE &&
        /* This is the state of the queried address */
        Info->State == MEM_COMMIT &&
        /* This is the protection of the queried address */
        Info->Protect == PAGE_READWRITE &&
        /* Of course this is private memory. */
        Info->Type == MEM_PRIVATE)
    {
        return;
    }
    RecursionFailed = TRUE;
    FailStatus = Status;
    FailInfo = *Info;
    FailAddress = Address;
    FailIteration = iteration - 1;
}

static
void
check_recursion(void)
{
    /* One check for all the iterations, the details only if one went wrong */
    ok(!RecursionFailed, "Iteration %d, address %p: status 0x%lx, allocation base %p (expected %p), "
       "base %p, allocation protect 0x%lx, state 0x%lx, protect 0x%lx, type 0x%lx\n",
       FailIteration, FailAddress, FailStatus, FailInfo.AllocationBase, StackAllocationBase,
       FailInfo.BaseAddress, FailInfo.AllocationProtect, FailInfo.State, FailInfo.Protect, FailInfo.Type);
}
