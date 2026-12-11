/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     An ncalrpc call from a thread that impersonates its own token at the identification or anonymous level
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 (build 19045), 64-bit and 32-bit, an ncalrpc server in another process running as the same
 * user and as LocalSystem: a thread binds to the endpoint, then impersonates a copy of its process token at
 * SecurityIdentification or SecurityAnonymous and calls: the call fails at once with RPC_S_ACCESS_DENIED (5) and the
 * server never sees it. At SecurityImpersonation the call is served. Here the server is this process (the default
 * descriptor); a call that waited for the server instead never returned while the server listened.
 */

#include <apitest.h>
#include <windows.h>
#include <rpc.h>
#include <stdio.h>

#include "appcontainer_client_c.h"

RPC_STATUS ac_server_add_endpoint(const char *endpoint, PSECURITY_DESCRIPTOR sd);
RPC_STATUS ac_server_start(void);
void ac_server_stop(void);
extern LONG g_ac_srv_calls;

#define CALL_WAIT 30000   /* ms: a call still running then is blocked */

static const char Endpoint[] = "rpcidentify-test";

typedef struct _CALL
{
    SECURITY_IMPERSONATION_LEVEL Level;
    DWORD Result;       /* 0: the call returned the right sum, else the status (exception code) it failed with */
} CALL, *PCALL;

static DWORD WINAPI CallThread(PVOID Parameter)
{
    PCALL Call = Parameter;
    char StringBinding[128];
    handle_t Binding = NULL;
    HANDLE Process = NULL, Token = NULL;
    RPC_STATUS Status;

    sprintf(StringBinding, "ncalrpc:[%s]", Endpoint);
    Status = RpcBindingFromStringBindingA((RPC_CSTR)StringBinding, &Binding);
    if (Status != RPC_S_OK)
    {
        Call->Result = 0x10000 | Status;
        return 0;
    }
    /* bound first, then the thread impersonates */
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &Process) ||
        !DuplicateTokenEx(Process, TOKEN_IMPERSONATE | TOKEN_QUERY, NULL, Call->Level, TokenImpersonation, &Token) ||
        !SetThreadToken(NULL, Token))
    {
        Call->Result = 0x20000 | GetLastError();
        goto Done;
    }
    RpcTryExcept
    {
        Call->Result = (ac_add(Binding, 2, 3) == 5) ? 0 : 0xbad;
    }
    RpcExcept(1)
    {
        Call->Result = RpcExceptionCode();
        if (Call->Result == 0)
            Call->Result = 0xbad;
    }
    RpcEndExcept
    RevertToSelf();
Done:
    if (Token) CloseHandle(Token);
    if (Process) CloseHandle(Process);
    RpcBindingFree(&Binding);
    return 0;
}

static void TestLevel(SECURITY_IMPERSONATION_LEVEL Level, const char *Name, DWORD Expected)
{
    CALL Call = { Level, 0xffffffff };
    LONG CallsBefore = g_ac_srv_calls;
    HANDLE Thread;
    DWORD Wait, Start = GetTickCount();

    Thread = CreateThread(NULL, 0, CallThread, &Call, 0, NULL);
    ok(Thread != NULL, "%s: CreateThread failed: %lu\n", Name, GetLastError());
    if (!Thread)
        return;
    Wait = WaitForSingleObject(Thread, CALL_WAIT);
    ok(Wait == WAIT_OBJECT_0, "%s: the call did not return in %u ms\n", Name, CALL_WAIT);
    if (Wait != WAIT_OBJECT_0)
    {
        /* blocked: leave it, the process ends after the test */
        CloseHandle(Thread);
        return;
    }
    CloseHandle(Thread);
    ok(Call.Result == Expected, "%s: result 0x%lx, expected 0x%lx\n", Name, Call.Result, Expected);
    if (Expected != 0)
    {
        ok(g_ac_srv_calls == CallsBefore, "%s: the server saw %ld calls\n", Name, g_ac_srv_calls - CallsBefore);
        ok(GetTickCount() - Start < 10000, "%s: failing took %lu ms\n", Name, GetTickCount() - Start);
    }
    else
    {
        ok(g_ac_srv_calls == CallsBefore + 1, "%s: the server saw %ld calls\n", Name, g_ac_srv_calls - CallsBefore);
    }
}

START_TEST(IdentifyLevelClient)
{
    RPC_STATUS Status;

    Status = ac_server_add_endpoint(Endpoint, NULL);
    ok(Status == RPC_S_OK, "RpcServerUseProtseqEp: %ld\n", Status);
    Status = ac_server_start();
    ok(Status == RPC_S_OK, "server start: %ld\n", Status);
    if (Status != RPC_S_OK)
        return;

    TestLevel(SecurityImpersonation, "impersonation", 0);
    TestLevel(SecurityIdentification, "identification", RPC_S_ACCESS_DENIED);
    TestLevel(SecurityAnonymous, "anonymous", RPC_S_ACCESS_DENIED);
    TestLevel(SecurityDelegation, "delegation", 0);

    ac_server_stop();
}
