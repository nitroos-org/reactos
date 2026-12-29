/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     RpcBindingCopy: a copy of a client binding handle is a handle of its own. Copies are made and freed on
 *              different threads, one step after the other:
 *              - every copy calls the server, also after the handle it was made from is freed,
 *              - the copies that are left keep working after each one that is freed, down to the last,
 *              - a new binding handle to the same server works after the last one is freed,
 *              - a handle without an endpoint can be copied, and both are freed,
 *              - nothing is left in the heaps for a server that is not used any more.
 *              The server lives in this process (corr_check_srv.c), over ncalrpc.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windows.h>
#include <stdio.h>
#include <rpc.h>

#include "corr_check_c.h"
#include "pageheap.inc"

RPC_STATUS corr_check_server_start(const char *endpoint);
void corr_check_server_stop(void);

#define COPIES 8
#define UNUSED_SERVERS 300

enum { STEP_COPY, STEP_CALL, STEP_FREE };

typedef struct
{
    int What;
    RPC_BINDING_HANDLE Binding;
    RPC_BINDING_HANDLE Copy;
    RPC_STATUS Status;
    int Result;
} STEP;

static DWORD WINAPI StepThread(void *Parameter)
{
    STEP *Step = Parameter;
    byte Data[3] = { 1, 2, 4 };

    switch (Step->What)
    {
    case STEP_COPY:
        Step->Status = RpcBindingCopy(Step->Binding, &Step->Copy);
        break;
    case STEP_CALL:
        RpcTryExcept
        {
            Step->Result = corr_param(Step->Binding, sizeof(Data), Data);
        }
        RpcExcept(EXCEPTION_EXECUTE_HANDLER)
        {
            Step->Status = RpcExceptionCode();
        }
        RpcEndExcept
        break;
    case STEP_FREE:
        Step->Status = RpcBindingFree(&Step->Binding);
        break;
    }
    return 0;
}

/* one step on a thread of its own; it has ended when this returns */
static STEP RunStep(int What, RPC_BINDING_HANDLE Binding)
{
    STEP Step = { What, Binding, NULL, RPC_S_OK, 0 };
    HANDLE Thread = CreateThread(NULL, 0, StepThread, &Step, 0, NULL);

    ok(Thread != NULL, "no thread: %lu\n", GetLastError());
    if (!Thread)
    {
        Step.Status = RPC_S_OUT_OF_THREADS;
        return Step;
    }
    WaitForSingleObject(Thread, INFINITE);
    CloseHandle(Thread);
    return Step;
}

static RPC_BINDING_HANDLE Bind(const char *Endpoint)
{
    char String[96];
    RPC_BINDING_HANDLE Binding = NULL;
    RPC_STATUS Status;

    if (Endpoint)
        sprintf(String, "ncalrpc:[%s]", Endpoint);
    else
        strcpy(String, "ncalrpc:");
    Status = RpcBindingFromStringBindingA((RPC_CSTR)String, &Binding);
    ok(Status == RPC_S_OK, "binding %s: %lu\n", String, Status);
    return Status == RPC_S_OK ? Binding : NULL;
}

static void Call(const char *When, int Index, RPC_BINDING_HANDLE Binding)
{
    STEP Step = RunStep(STEP_CALL, Binding);

    ok(Step.Status == RPC_S_OK && Step.Result == 7, "%s, handle %d: status %lu, returned %d\n",
       When, Index, Step.Status, Step.Result);
}

static void Free(int Index, RPC_BINDING_HANDLE Binding)
{
    STEP Step = RunStep(STEP_FREE, Binding);

    ok(Step.Status == RPC_S_OK && Step.Binding == NULL, "free of handle %d: status %lu, handle %p\n",
       Index, Step.Status, Step.Binding);
}

static void CopiesOfOneHandle(const char *Endpoint)
{
    RPC_BINDING_HANDLE Handles[COPIES + 1] = { NULL };
    STEP Step;
    int i, j;

    Handles[0] = Bind(Endpoint);
    if (!Handles[0])
        return;
    /* the first half before the first call, the others while there is a connection; each from the one before it */
    for (i = 1; i <= COPIES; i++)
    {
        if (i == COPIES / 2)
            Call("first call", 0, Handles[0]);
        Step = RunStep(STEP_COPY, Handles[i - 1]);
        ok(Step.Status == RPC_S_OK && Step.Copy && Step.Copy != Handles[i - 1], "copy %d: status %lu, handle %p of %p\n",
           i, Step.Status, Step.Copy, Handles[i - 1]);
        if (Step.Status != RPC_S_OK || !Step.Copy)
            break;
        Handles[i] = Step.Copy;
    }
    j = i;
    for (i = 0; i < j; i++)
        Call("all handles", i, Handles[i]);
    for (i = 0; i < j; i++)
    {
        Free(i, Handles[i]);
        if (i + 1 < j)
        {
            Call("next handle", i + 1, Handles[i + 1]);
            Call("last handle", j - 1, Handles[j - 1]);
        }
    }
    Handles[0] = Bind(Endpoint);
    if (Handles[0])
    {
        Call("new handle", 0, Handles[0]);
        Free(0, Handles[0]);
    }
}

static void CopyWithoutEndpoint(void)
{
    RPC_BINDING_HANDLE Binding = Bind(NULL);
    STEP Step;

    if (!Binding)
        return;
    Step = RunStep(STEP_COPY, Binding);
    ok(Step.Status == RPC_S_OK && Step.Copy, "copy: status %lu, handle %p\n", Step.Status, Step.Copy);
    Free(0, Binding);
    if (Step.Copy)
        Free(1, Step.Copy);
}

/* the busy bytes of all heaps of the process */
static SIZE_T HeapBusy(void)
{
    HANDLE Heaps[64];
    PROCESS_HEAP_ENTRY Entry;
    DWORD Count, i;
    SIZE_T Total = 0;

    Count = GetProcessHeaps(ARRAYSIZE(Heaps), Heaps);
    if (Count > ARRAYSIZE(Heaps))
        Count = ARRAYSIZE(Heaps);
    for (i = 0; i < Count; i++)
    {
        if (!HeapLock(Heaps[i]))
            continue;
        Entry.lpData = NULL;
        while (HeapWalk(Heaps[i], &Entry))
            if (Entry.wFlags & PROCESS_HEAP_ENTRY_BUSY)
                Total += Entry.cbData;
        HeapUnlock(Heaps[i]);
    }
    return Total;
}

/* a handle, a copy, both freed, for one server name after the other (nobody listens there, nobody is called) */
static void UnusedServers(int First, int Count)
{
    char Endpoint[64];
    RPC_BINDING_HANDLE Binding, Copy;
    RPC_STATUS Status;
    int i;

    for (i = First; i < First + Count; i++)
    {
        sprintf(Endpoint, "binding_copy_unused_%lu_%d", GetCurrentProcessId(), i);
        Binding = Bind(Endpoint);
        if (!Binding)
            return;
        Copy = NULL;
        Status = RpcBindingCopy(Binding, &Copy);
        ok(Status == RPC_S_OK && Copy, "copy %d: status %lu\n", i, Status);
        RpcBindingFree(&Binding);
        if (Copy)
            RpcBindingFree(&Copy);
    }
}

static void NothingLeft(void)
{
    SIZE_T Before, After;

    UnusedServers(0, 20);
    Before = HeapBusy();
    UnusedServers(20, UNUSED_SERVERS);
    After = HeapBusy();
    ok(After < Before + UNUSED_SERVERS * 100, "%d servers left %ld bytes in the heaps\n", UNUSED_SERVERS,
       (long)(After - Before));
}

START_TEST(BindingCopy)
{
    char Endpoint[64];
    RPC_STATUS Status;

    /* counted without page heap, which keeps blocks of its own */
    if (!GetEnvironmentVariableA(PAGE_HEAP_ENV, NULL, 0))
        NothingLeft();

    if (RunUnderPageHeap("BindingCopy"))
        return;

    sprintf(Endpoint, "binding_copy_test_%lu", GetCurrentProcessId());
    Status = corr_check_server_start(Endpoint);
    ok(Status == RPC_S_OK, "server start: %lu\n", Status);
    if (Status != RPC_S_OK)
        return;
    CopiesOfOneHandle(Endpoint);
    CopyWithoutEndpoint();
    corr_check_server_stop();
}
