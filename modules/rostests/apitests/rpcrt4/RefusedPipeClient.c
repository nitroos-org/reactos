/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     An ncacn_np call that cannot open the endpoint's pipe: RPC_S_ACCESS_DENIED for a client that the pipe
 *              refuses and for a thread that impersonates at the identification or anonymous level,
 *              RPC_S_SERVER_UNAVAILABLE for an endpoint that does not exist, RPC_S_INVALID_ENDPOINT_FORMAT for a
 *              name below that of an endpoint. An ncalrpc call to such a name fails at once
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The server is this process. The clients are threads of it that impersonate a copy of their own process token, and a
 * copy of this program at Low integrity, without enabled Administrators. One endpoint refuses that copy by its access
 * list, one by its label. Every client process and every thread has an endpoint of its own to call, so that no call
 * finds a connection that another one made. Windows 10 22H2 gives the same status for each call.
 */

#include <apitest.h>
#include <windows.h>
#include <rpc.h>
#include <sddl.h>
#include <stdio.h>

#include "appcontainer_client_c.h"

RPC_STATUS ac_server_start(void);
void ac_server_stop(void);
extern LONG g_ac_srv_calls;

#define CALL_WAIT   10000   /* ms: a client that runs longer is blocked */
#define BLOCKED     0xffffffff

/* 0x12019b: what a client needs (FILE_READ_DATA, FILE_WRITE_DATA, the EA and attribute rights, SYNCHRONIZE, READ_CONTROL) */
#define SD_OPEN     "D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x12019b;;;WD)S:(ML;;NW;;;LW)"
#define SD_LIST     "D:(A;;GA;;;SY)(A;;GA;;;BA)S:(ML;;NW;;;LW)"
#define SD_LABEL    "D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x12019b;;;WD)S:(ML;;NW;;;ME)"

static char Prefix[64];     /* of the pipe names of this run */

/* The name of an ncalrpc endpoint has no \pipe\ before it */
#define IS_LOCAL(Name)  (!strncmp(Name, "lrpc", 4))

static void MakeEndpoint(char *Endpoint, const char *PipePrefix, const char *Name)
{
    sprintf(Endpoint, "%s%s", IS_LOCAL(Name) ? PipePrefix + strlen("\\pipe\\") : PipePrefix, Name);
}

/* One call on the endpoint Name: 0 for a call that returned the right sum, else the status it failed with */
static DWORD Call(const char *PipePrefix, const char *Name, HANDLE Token)
{
    char Endpoint[128];
    RPC_CSTR StringBinding = NULL;
    handle_t Binding = NULL;
    RPC_STATUS Status;
    DWORD Result;

    MakeEndpoint(Endpoint, PipePrefix, Name);
    Status = RpcStringBindingComposeA(NULL, (RPC_CSTR)(IS_LOCAL(Name) ? "ncalrpc" : "ncacn_np"), NULL, (RPC_CSTR)Endpoint, NULL, &StringBinding);
    if (Status == RPC_S_OK)
    {
        Status = RpcBindingFromStringBindingA(StringBinding, &Binding);
        RpcStringFreeA(&StringBinding);
    }
    if (Status != RPC_S_OK)
        return 0x10000 | Status;
    /* bound first, then the thread impersonates */
    if (Token && !SetThreadToken(NULL, Token))
    {
        Result = 0x20000 | GetLastError();
        RpcBindingFree(&Binding);
        return Result;
    }
    RpcTryExcept
    {
        Result = (ac_add(Binding, 2, 3) == 5) ? 0 : 0xbad;
    }
    RpcExcept(1)
    {
        Result = RpcExceptionCode();
        if (Result == 0)
            Result = 0xbad;
    }
    RpcEndExcept
    RevertToSelf();
    RpcBindingFree(&Binding);
    return Result;
}

typedef struct _CLIENT
{
    const char *Name;
    HANDLE Token;
    DWORD Result;
} CLIENT, *PCLIENT;

static DWORD WINAPI ClientThread(PVOID Parameter)
{
    PCLIENT Client = Parameter;

    Client->Result = Call(Prefix, Client->Name, Client->Token);
    return 0;
}

static void Check(const char *What, DWORD Result, DWORD Expected, LONG CallsBefore, DWORD Elapsed)
{
    LONG Served = g_ac_srv_calls - CallsBefore;

    ok(Result == Expected, "%s: the call ended with %lu (0x%lx), expected %lu\n", What, Result, Result, Expected);
    ok(Served == (Expected == 0), "%s: the server saw %ld calls\n", What, Served);
    trace("%s: %lu after %lu ms\n", What, Result, Elapsed);
}

/* A thread of this process that impersonates its process token at Level */
static void TestThread(const char *Name, const char *What, SECURITY_IMPERSONATION_LEVEL Level, DWORD Expected)
{
    static CLIENT Client;       /* static: a blocked thread outlives this function */
    HANDLE Process = NULL, Thread;
    LONG Calls = g_ac_srv_calls;
    DWORD Start = GetTickCount(), Wait;

    Client.Name = Name;
    Client.Token = NULL;
    Client.Result = BLOCKED;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &Process) ||
        !DuplicateTokenEx(Process, TOKEN_IMPERSONATE | TOKEN_QUERY, NULL, Level, TokenImpersonation, &Client.Token))
    {
        ok(0, "%s: no token: %lu\n", What, GetLastError());
        if (Process)
            CloseHandle(Process);
        return;
    }
    CloseHandle(Process);
    Thread = CreateThread(NULL, 0, ClientThread, &Client, 0, NULL);
    ok(Thread != NULL, "%s: CreateThread: %lu\n", What, GetLastError());
    if (Thread)
    {
        Wait = WaitForSingleObject(Thread, CALL_WAIT);
        CloseHandle(Thread);
        if (Wait != WAIT_OBJECT_0)
        {
            ok(0, "%s: the call did not return in %u ms\n", What, CALL_WAIT);
            return;
        }
        Check(What, Client.Result, Expected, Calls, GetTickCount() - Start);
    }
    CloseHandle(Client.Token);
}

/* The token of this process without enabled Administrators, at Low integrity */
static HANDLE LowToken(void)
{
    BYTE Admins[SECURITY_MAX_SID_SIZE], Low[SECURITY_MAX_SID_SIZE];
    DWORD AdminsSize = sizeof(Admins), LowSize = sizeof(Low);
    SID_AND_ATTRIBUTES Disable = { Admins, 0 };
    TOKEN_MANDATORY_LABEL Label = { { Low, SE_GROUP_INTEGRITY } };
    HANDLE Process = NULL, Token = NULL;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &Process))
        return NULL;
    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, Admins, &AdminsSize) ||
        !CreateWellKnownSid(WinLowLabelSid, NULL, Low, &LowSize) ||
        !CreateRestrictedToken(Process, 0, 1, &Disable, 0, NULL, 0, NULL, &Token))
    {
        Token = NULL;
    }
    else if (!SetTokenInformation(Token, TokenIntegrityLevel, &Label, sizeof(Label) + LowSize))
    {
        CloseHandle(Token);
        Token = NULL;
    }
    CloseHandle(Process);
    return Token;
}

/* A copy of this program at Low integrity makes the call; its exit code is the result */
static void TestLowProcess(HANDLE Token, const char *Name, const char *What, DWORD Expected)
{
    char Exe[MAX_PATH], CommandLine[MAX_PATH + 160];
    STARTUPINFOA Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Info;
    LONG Calls = g_ac_srv_calls;
    DWORD Start = GetTickCount(), Result = BLOCKED;

    GetModuleFileNameA(NULL, Exe, sizeof(Exe));
    sprintf(CommandLine, "\"%s\" RefusedPipeClient child %s %s", Exe, Prefix, Name);
    if (!CreateProcessAsUserA(Token, Exe, CommandLine, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &Startup, &Info))
    {
        ok(0, "%s: CreateProcessAsUser: %lu\n", What, GetLastError());
        return;
    }
    if (WaitForSingleObject(Info.hProcess, CALL_WAIT) == WAIT_OBJECT_0)
    {
        GetExitCodeProcess(Info.hProcess, &Result);
        Check(What, Result, Expected, Calls, GetTickCount() - Start);
    }
    else
    {
        ok(0, "%s: the client did not end in %u ms\n", What, CALL_WAIT);
        TerminateProcess(Info.hProcess, 1);
        WaitForSingleObject(Info.hProcess, 5000);
    }
    CloseHandle(Info.hThread);
    CloseHandle(Info.hProcess);
}

static BOOL AddEndpoint(const char *Name, const char *Text)
{
    char Endpoint[128];
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    RPC_STATUS Status;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(Text, SDDL_REVISION_1, &Descriptor, NULL))
    {
        ok(0, "descriptor %s: %lu\n", Text, GetLastError());
        return FALSE;
    }
    MakeEndpoint(Endpoint, Prefix, Name);
    Status = RpcServerUseProtseqEpA((RPC_CSTR)(IS_LOCAL(Name) ? "ncalrpc" : "ncacn_np"), RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)Endpoint, Descriptor);
    ok(Status == RPC_S_OK, "RpcServerUseProtseqEp %s: %ld\n", Endpoint, Status);
    LocalFree(Descriptor);
    return Status == RPC_S_OK;
}

START_TEST(RefusedPipeClient)
{
    static const struct
    {
        const char *Name, *Descriptor;
    } Endpoints[] =
    {
        { "impersonation", SD_OPEN }, { "identification", SD_OPEN }, { "anonymous", SD_OPEN },
        { "low", SD_OPEN }, { "low-list", SD_LIST }, { "low-label", SD_LABEL },
        { "lrpc", SD_OPEN },
    };
    HANDLE Token;
    TOKEN_ELEVATION Elevation = { 0 };
    DWORD Size, i;
    RPC_STATUS Status;
    int argc;
    char **argv;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 5 && !strcmp(argv[2], "child"))
        ExitProcess(Call(argv[3], argv[4], NULL));

    /* The endpoints are open to Administrators in full, and the server makes one more instance for every client */
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
    {
        GetTokenInformation(Token, TokenElevation, &Elevation, sizeof(Elevation), &Size);
        CloseHandle(Token);
    }
    if (!Elevation.TokenIsElevated)
    {
        skip("not elevated\n");
        return;
    }

    sprintf(Prefix, "\\pipe\\rpcrefused-%lu-", GetCurrentProcessId());
    for (i = 0; i < RTL_NUMBER_OF(Endpoints); i++)
    {
        if (!AddEndpoint(Endpoints[i].Name, Endpoints[i].Descriptor))
            return;
    }
    Status = ac_server_start();
    ok(Status == RPC_S_OK, "server start: %ld\n", Status);
    if (Status != RPC_S_OK)
        return;

    TestThread("impersonation", "thread at the impersonation level", SecurityImpersonation, 0);
    TestThread("identification", "thread at the identification level", SecurityIdentification, RPC_S_ACCESS_DENIED);
    TestThread("anonymous", "thread at the anonymous level", SecurityAnonymous, RPC_S_ACCESS_DENIED);
    /* no such endpoint: whoever asks, the server is not there */
    TestThread("missing", "no endpoint", SecurityImpersonation, RPC_S_SERVER_UNAVAILABLE);
    TestThread("impersonation\\below", "a name below an endpoint", SecurityImpersonation, RPC_S_INVALID_ENDPOINT_FORMAT);

    Token = LowToken();
    ok(Token != NULL, "no Low token: %lu\n", GetLastError());
    if (Token)
    {
        TestLowProcess(Token, "low", "Low process, open endpoint", 0);
        TestLowProcess(Token, "low-list", "Low process, refused by the access list", RPC_S_ACCESS_DENIED);
        TestLowProcess(Token, "low-label", "Low process, refused by the label", RPC_S_ACCESS_DENIED);
        TestLowProcess(Token, "missing", "Low process, no endpoint", RPC_S_SERVER_UNAVAILABLE);
        CloseHandle(Token);
    }

    /* last: a client that never returns goes on until the process ends */
    TestThread("lrpc", "ncalrpc endpoint", SecurityImpersonation, 0);
    TestThread("lrpc-missing", "ncalrpc, no endpoint", SecurityImpersonation, RPC_S_SERVER_UNAVAILABLE);
    TestThread("lrpc\\below", "ncalrpc, a name below an endpoint", SecurityImpersonation, RPC_S_SERVER_UNAVAILABLE);

    ac_server_stop();
}
