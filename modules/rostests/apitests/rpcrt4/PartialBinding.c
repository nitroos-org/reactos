/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A client binding handle without an endpoint gets one from the endpoint mapper with its first call, and is
 *              then used by other threads. Each step runs on a thread of its own, one after the other:
 *              - the first call gives the handle the registered endpoint, the calls of other threads use it,
 *              - a copy made before that has no endpoint and gets its own with its first call; one made after it has the
 *                endpoint,
 *              - RpcEpResolveBinding does the same without a call, and may be repeated,
 *              - a handle that has an endpoint works after the endpoint is no longer registered; a new handle does not
 *                find one, and works after the endpoint is registered again,
 *              - RpcBindingReset removes the endpoint, and the next call gets it again. A copy made before that keeps
 *                its endpoint, one made after it has none. A handle without an endpoint can be reset too.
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

#define CALLERS 4

enum { STEP_CALL, STEP_RESOLVE };

typedef struct
{
    int What;
    RPC_BINDING_HANDLE Binding;
    RPC_STATUS Status;
    int Result;
} STEP;

static char OurEndpoint[64];

static DWORD WINAPI StepThread(void *Parameter)
{
    STEP *Step = Parameter;
    byte Data[3] = { 1, 2, 4 };

    if (Step->What == STEP_RESOLVE)
    {
        Step->Status = RpcEpResolveBinding(Step->Binding, corr_check_v1_0_c_ifspec);
        return 0;
    }
    RpcTryExcept
    {
        Step->Result = corr_param(Step->Binding, sizeof(Data), Data);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Step->Status = RpcExceptionCode();
    }
    RpcEndExcept
    return 0;
}

/* one step on a thread of its own; it has ended when this returns */
static STEP RunStep(int What, RPC_BINDING_HANDLE Binding)
{
    STEP Step = { What, Binding, RPC_S_OK, 0 };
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

static void Call(const char *When, RPC_BINDING_HANDLE Binding)
{
    STEP Step = RunStep(STEP_CALL, Binding);

    ok(Step.Status == RPC_S_OK && Step.Result == 7, "%s: status %lu, returned %d\n", When, Step.Status, Step.Result);
}

static void Resolve(const char *When, RPC_BINDING_HANDLE Binding)
{
    STEP Step = RunStep(STEP_RESOLVE, Binding);

    ok(Step.Status == RPC_S_OK, "%s: status %lu\n", When, Step.Status);
}

/* the endpoint of a binding handle, "" if it has none */
static void GetEndpoint(RPC_BINDING_HANDLE Binding, char *Endpoint, size_t Size)
{
    RPC_CSTR String = NULL, Found = NULL;

    Endpoint[0] = 0;
    if (RpcBindingToStringBindingA(Binding, &String) != RPC_S_OK)
    {
        strcpy(Endpoint, "?");
        return;
    }
    if (RpcStringBindingParseA(String, NULL, NULL, NULL, &Found, NULL) == RPC_S_OK && Found)
    {
        lstrcpynA(Endpoint, (char *)Found, (int)Size);
        RpcStringFreeA(&Found);
    }
    RpcStringFreeA(&String);
}

static void CheckEndpoint(const char *When, RPC_BINDING_HANDLE Binding, const char *Expected)
{
    char Endpoint[64];

    GetEndpoint(Binding, Endpoint, sizeof(Endpoint));
    ok(!_stricmp(Endpoint, Expected), "%s: endpoint '%s', expected '%s'\n", When, Endpoint, Expected);
}

static RPC_BINDING_HANDLE Partial(void)
{
    RPC_BINDING_HANDLE Binding = NULL;
    RPC_STATUS Status = RpcBindingFromStringBindingA((RPC_CSTR)"ncalrpc:", &Binding);

    ok(Status == RPC_S_OK, "binding: %lu\n", Status);
    return Status == RPC_S_OK ? Binding : NULL;
}

static RPC_BINDING_HANDLE Copy(RPC_BINDING_HANDLE Binding)
{
    RPC_BINDING_HANDLE New = NULL;
    RPC_STATUS Status = RpcBindingCopy(Binding, &New);

    ok(Status == RPC_S_OK && New, "copy: %lu\n", Status);
    return Status == RPC_S_OK ? New : NULL;
}

static void FirstCall(void)
{
    RPC_BINDING_HANDLE Binding = Partial(), Before, After;
    int i;

    if (!Binding)
        return;
    CheckEndpoint("new handle", Binding, "");
    Before = Copy(Binding);
    for (i = 0; i < CALLERS; i++)
    {
        Call("calls through one handle", Binding);
        CheckEndpoint("calls through one handle", Binding, OurEndpoint);
    }
    After = Copy(Binding);
    RpcBindingFree(&Binding);
    if (Before)
    {
        CheckEndpoint("copy made before the first call", Before, "");
        Call("copy made before the first call", Before);
        CheckEndpoint("the same copy after a call", Before, OurEndpoint);
        RpcBindingFree(&Before);
    }
    if (After)
    {
        CheckEndpoint("copy made after the first call", After, OurEndpoint);
        Call("copy made after the first call", After);
        RpcBindingFree(&After);
    }
}

static void ResolveAndReset(void)
{
    RPC_BINDING_HANDLE Binding = Partial(), Before, After;
    RPC_STATUS Status;
    int i;

    if (!Binding)
        return;
    Status = RpcBindingReset(Binding);
    ok(Status == RPC_S_OK, "reset of a new handle: %lu\n", Status);
    CheckEndpoint("reset of a new handle", Binding, "");
    for (i = 0; i < CALLERS; i++)
    {
        Resolve("resolve", Binding);
        CheckEndpoint("resolve", Binding, OurEndpoint);
    }
    Call("resolved handle", Binding);
    Before = Copy(Binding);
    for (i = 0; i < 2; i++)
    {
        Status = RpcBindingReset(Binding);
        ok(Status == RPC_S_OK, "reset %d: %lu\n", i, Status);
        CheckEndpoint("reset", Binding, "");
    }
    After = Copy(Binding);
    if (Before)
    {
        CheckEndpoint("copy made before the reset", Before, OurEndpoint);
        Call("copy made before the reset", Before);
        RpcBindingFree(&Before);
    }
    if (After)
    {
        CheckEndpoint("copy made after the reset", After, "");
        Call("copy made after the reset", After);
        CheckEndpoint("the same copy after a call", After, OurEndpoint);
        RpcBindingFree(&After);
    }
    Call("reset handle", Binding);
    CheckEndpoint("reset handle after a call", Binding, OurEndpoint);
    RpcBindingFree(&Binding);
}

static void EndpointNotRegistered(RPC_BINDING_VECTOR *Vector)
{
    RPC_BINDING_HANDLE Resolved = Partial(), New = Partial();
    RPC_STATUS Status;
    STEP Step;

    if (Resolved && New)
    {
        Call("before the endpoint is removed", Resolved);
        Status = RpcEpUnregister(corr_check_v1_0_c_ifspec, Vector, NULL);
        ok(Status == RPC_S_OK, "unregister: %lu\n", Status);
        Call("resolved handle, endpoint removed", Resolved);
        Step = RunStep(STEP_CALL, New);
        ok(Step.Status != RPC_S_OK, "new handle, endpoint removed: the call returned %d\n", Step.Result);
        CheckEndpoint("new handle, endpoint removed", New, "");
        Status = RpcEpRegisterA(corr_check_v1_0_c_ifspec, Vector, NULL, (RPC_CSTR)"partial binding test");
        ok(Status == RPC_S_OK, "register again: %lu\n", Status);
        Call("the same handle, endpoint registered again", New);
        CheckEndpoint("the same handle, endpoint registered again", New, OurEndpoint);
    }
    if (Resolved)
        RpcBindingFree(&Resolved);
    if (New)
        RpcBindingFree(&New);
}

START_TEST(PartialBinding)
{
    RPC_BINDING_VECTOR *All = NULL, Ours;
    RPC_STATUS Status;
    char Endpoint[64];
    ULONG i;

    if (RunUnderPageHeap("PartialBinding"))
        return;

    sprintf(OurEndpoint, "partial_binding_%lu", GetCurrentProcessId());
    Status = corr_check_server_start(OurEndpoint);
    ok(Status == RPC_S_OK, "server start: %lu\n", Status);
    if (Status != RPC_S_OK)
        return;
    Status = RpcServerInqBindings(&All);
    ok(Status == RPC_S_OK, "RpcServerInqBindings: %lu\n", Status);
    Ours.Count = 0;
    for (i = 0; Status == RPC_S_OK && i < All->Count; i++)
    {
        GetEndpoint(All->BindingH[i], Endpoint, sizeof(Endpoint));
        if (!_stricmp(Endpoint, OurEndpoint))
        {
            Ours.Count = 1;
            Ours.BindingH[0] = All->BindingH[i];
        }
    }
    ok(Ours.Count == 1, "the endpoint of the test is not among the bindings\n");
    if (Ours.Count == 1)
    {
        Status = RpcEpRegisterA(corr_check_v1_0_c_ifspec, &Ours, NULL, (RPC_CSTR)"partial binding test");
        ok(Status == RPC_S_OK, "register: %lu\n", Status);
        if (Status == RPC_S_OK)
        {
            FirstCall();
            ResolveAndReset();
            EndpointNotRegistered(&Ours);
            RpcEpUnregister(corr_check_v1_0_c_ifspec, &Ours, NULL);
        }
    }
    if (All)
        RpcBindingVectorFree(&All);
    corr_check_server_stop();
}
