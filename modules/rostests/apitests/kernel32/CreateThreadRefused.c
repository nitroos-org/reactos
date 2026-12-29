/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A thread that is refused late in its creation takes no memory of the process with it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The security descriptor of the new thread has a label above the level of the caller, which needs a privilege that is
 * not enabled. CreateThread fails and releases the stacks. Memory that is allocated next can get their addresses and
 * has to stay. The caller runs on one processor and other threads of the test keep the rest busy, all with a higher
 * priority than the refused thread has, so that whatever is left of that one runs only after the allocations.
 */

#include "precomp.h"

#include <sddl.h>

#define ROUNDS 20
#define BLOCKS 8
#define STACK_SIZE 0x100000

static DWORD WINAPI Thread(PVOID Parameter)
{
    return 0;
}

static HANDLE Go;
static volatile LONG Busy, Release;

/* Keeps one processor busy from the event Go until Release is set */
static DWORD WINAPI Occupy(PVOID Mask)
{
    SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)Mask);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    while (WaitForSingleObject(Go, INFINITE) == WAIT_OBJECT_0 && Release != 2)
    {
        InterlockedIncrement(&Busy);
        while (!Release)
            YieldProcessor();
        InterlockedDecrement(&Busy);
        while (Release == 1)
            Sleep(1);
    }
    return 0;
}

static DWORD OwnLevel(void)
{
    BYTE Buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    DWORD Length, Level = MAXDWORD;
    HANDLE Token;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return MAXDWORD;
    if (GetTokenInformation(Token, TokenIntegrityLevel, Buffer, sizeof(Buffer), &Length))
        Level = *GetSidSubAuthority(((PTOKEN_MANDATORY_LABEL)Buffer)->Label.Sid, 0);
    CloseHandle(Token);
    return Level;
}

START_TEST(CreateThreadRefused)
{
    /* As CreateThread allocates in a 32-bit process on 64-bit ReactOS: the stack of the thread, then the 64-bit stack that
     * belongs to it. So the blocks begin where the stacks began */
    static const SIZE_T Sizes[] = { STACK_SIZE, 0x60000 };
    SECURITY_ATTRIBUTES Attributes = { sizeof(Attributes), NULL, FALSE };
    MEMORY_BASIC_INFORMATION Info;
    char Descriptor[64];
    DWORD Level, Error, i, j, Lost = 0, Changed = 0, NotFreed = 0, NotRefused = 0;
    DWORD_PTR ProcessMask, SystemMask, Own, Bit, OldMask;
    ULONG *Block[BLOCKS];
    HANDLE New, Helper[MAXIMUM_WAIT_OBJECTS];
    LONG Helpers = 0;

    Level = OwnLevel();
    if (Level >= SECURITY_MANDATORY_SYSTEM_RID)
    {
        skip("no level above the one of the caller (0x%lx)\n", Level);
        return;
    }
    sprintf(Descriptor, "S:(ML;;NW;;;S-1-16-%lu)", Level + 0x1000);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(Descriptor, SDDL_REVISION_1, &Attributes.lpSecurityDescriptor, NULL))
    {
        skip("no descriptor from %s: %lu\n", Descriptor, GetLastError());
        return;
    }
    ok(GetProcessAffinityMask(GetCurrentProcess(), &ProcessMask, &SystemMask), "GetProcessAffinityMask: %lu\n", GetLastError());
    Own = ProcessMask & (0 - ProcessMask);
    OldMask = SetThreadAffinityMask(GetCurrentThread(), Own);
    ok(OldMask != 0, "SetThreadAffinityMask: %lu\n", GetLastError());
    Go = CreateEventW(NULL, TRUE, FALSE, NULL);
    ok(Go != NULL, "CreateEvent: %lu\n", GetLastError());
    for (Bit = Own << 1; Bit && Helpers < MAXIMUM_WAIT_OBJECTS; Bit <<= 1)
    {
        if (!(ProcessMask & Bit))
            continue;
        Helper[Helpers] = CreateThread(NULL, 0, Occupy, (PVOID)Bit, 0, NULL);
        ok(Helper[Helpers] != NULL, "CreateThread: %lu\n", GetLastError());
        if (Helper[Helpers])
            Helpers++;
    }
    ok(SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL), "SetThreadPriority: %lu\n", GetLastError());

    for (i = 0; i < ROUNDS; i++)
    {
        while (Busy)
            Sleep(1);
        Release = 0;
        SetEvent(Go);
        while (Busy != Helpers)
            Sleep(1);
        SetLastError(0xdeadbeef);
        New = CreateThread(&Attributes, STACK_SIZE, Thread, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
        Error = GetLastError();
        for (j = 0; j < BLOCKS; j++)
        {
            Block[j] = VirtualAlloc(NULL, Sizes[j % RTL_NUMBER_OF(Sizes)], MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            if (Block[j])
                *Block[j] = 0x12345678 + j;
        }
        ResetEvent(Go);
        InterlockedExchange(&Release, 1);
        if (New || Error != ERROR_PRIVILEGE_NOT_HELD)
        {
            NotRefused++;
            if (NotRefused == 1)
                trace("CreateThread returned %p, error %lu\n", New, Error);
        }
        if (New)
        {
            WaitForSingleObject(New, 10000);
            CloseHandle(New);
        }
        Sleep(10);
        for (j = 0; j < BLOCKS; j++)
        {
            if (!Block[j])
                continue;
            if (!VirtualQuery(Block[j], &Info, sizeof(Info)) || Info.State != MEM_COMMIT || Info.AllocationBase != Block[j])
            {
                Lost++;
                if (Lost == 1)
                    trace("round %lu: block %lu at %p has the state 0x%lx\n", i, j, Block[j], Info.State);
                continue;
            }
            if (*Block[j] != 0x12345678 + j)
                Changed++;
            if (!VirtualFree(Block[j], 0, MEM_RELEASE))
                NotFreed++;
        }
    }
    /* The label is only a way to get a refused thread; whether it is refused is not what this test is about */
    if (NotRefused)
        skip("%lu of %u threads were not refused\n", NotRefused, ROUNDS);
    ok(Lost == 0, "%lu of %u blocks were gone\n", Lost, ROUNDS * BLOCKS);
    ok(Changed == 0, "%lu of %u blocks had other contents\n", Changed, ROUNDS * BLOCKS);
    ok(NotFreed == 0, "%lu of %u blocks could not be released\n", NotFreed, ROUNDS * BLOCKS);

    /* A thread that is not refused starts and ends as ever */
    New = CreateThread(NULL, 0, Thread, NULL, 0, NULL);
    ok(New != NULL, "CreateThread: %lu\n", GetLastError());
    if (New)
    {
        ok(WaitForSingleObject(New, 10000) == WAIT_OBJECT_0, "the thread did not end\n");
        CloseHandle(New);
    }
    InterlockedExchange(&Release, 2);
    SetEvent(Go);
    if (Helpers)
        ok(WaitForMultipleObjects(Helpers, Helper, TRUE, 10000) != WAIT_TIMEOUT, "the helpers did not end\n");
    while (Helpers)
        CloseHandle(Helper[--Helpers]);
    CloseHandle(Go);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
    SetThreadAffinityMask(GetCurrentThread(), OldMask);
    LocalFree(Attributes.lpSecurityDescriptor);
}
