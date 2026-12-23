/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     RpcImpersonateClient after the client process has ended while the server held its call (ncalrpc and
 *              ncacn_np, no authentication service): RPC_S_NO_CONTEXT_AVAILABLE and no token on the thread
 *              (measured on Windows 10.0.19045, x64 and x86, admin and standard user, both transports).
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#include <stdio.h>
#include <windows.h>
#include <rpc.h>
#include <rpcdcep.h>

static const RPC_SYNTAX_IDENTIFIER ndr_syntax =
{
    { 0x8A885D04, 0x1CEB, 0x11C9, { 0x9F, 0xE8, 0x08, 0x00, 0x2B, 0x10, 0x48, 0x60 } }, { 2, 0 }
};

static RPC_SERVER_INTERFACE server_if;
static RPC_CLIENT_INTERFACE client_if;
static RPC_DISPATCH_TABLE dispatch_table;

static HANDLE g_in_call, g_go, g_done;
static RPC_STATUS g_imp_status;
static DWORD g_token_error;

static void WINAPI dispatch(PRPC_MESSAGE msg)
{
    HANDLE token;

    if (msg->ProcNum == 1)
    {
        /* held until the client process has been ended */
        SetEvent(g_in_call);
        WaitForSingleObject(g_go, 30000);
        g_imp_status = RpcImpersonateClient(msg->Handle);
        if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token))
        {
            g_token_error = 0;
            CloseHandle(token);
        }
        else
        {
            g_token_error = GetLastError();
        }
        if (g_imp_status == RPC_S_OK)
            RpcRevertToSelf();
        SetThreadToken(NULL, NULL);
        SetEvent(g_done);
    }
    msg->BufferLength = sizeof(int);
    if (I_RpcGetBuffer(msg) == RPC_S_OK)
        *(int *)msg->Buffer = 1;
}

static void init_interface(void)
{
    static RPC_DISPATCH_FUNCTION functions[2] = { (RPC_DISPATCH_FUNCTION)dispatch, (RPC_DISPATCH_FUNCTION)dispatch };
    GUID id = { 0x5ec0af30, 0x4321, 0x1234, { 0, 0, 0, 0, 0, 0, 0, 1 } };

    dispatch_table.DispatchTableCount = 2;
    dispatch_table.DispatchTable = functions;
    server_if.Length = sizeof(RPC_SERVER_INTERFACE);
    server_if.InterfaceId.SyntaxGUID = id;
    server_if.InterfaceId.SyntaxVersion.MajorVersion = 1;
    server_if.TransferSyntax = ndr_syntax;
    server_if.DispatchTable = &dispatch_table;
    client_if.Length = sizeof(RPC_CLIENT_INTERFACE);
    client_if.InterfaceId = server_if.InterfaceId;
    client_if.TransferSyntax = ndr_syntax;
}

/* the child process: one call of procedure 1, which the server holds until this process is ended */
static int run_client(const char *protseq, const char *endpoint)
{
    RPC_CSTR string = NULL;
    RPC_BINDING_HANDLE binding = NULL;
    RPC_MESSAGE msg;

    init_interface();
    if (RpcStringBindingComposeA(NULL, (RPC_CSTR)protseq, NULL, (RPC_CSTR)endpoint, NULL, &string) != RPC_S_OK)
        return 1;
    if (RpcBindingFromStringBindingA(string, &binding) != RPC_S_OK)
        return 1;
    RpcStringFreeA(&string);
    memset(&msg, 0, sizeof(msg));
    msg.Handle = binding;
    msg.RpcInterfaceInformation = &client_if;
    msg.ProcNum = 1;
    msg.DataRepresentation = 0x10;
    msg.BufferLength = 4;
    if (I_RpcGetBuffer(&msg) == RPC_S_OK)
    {
        memset(msg.Buffer, 0, 4);
        I_RpcSendReceive(&msg);
    }
    return 0;
}

static void test_client_gone(const char *protseq, const char *endpoint)
{
    char exe[MAX_PATH], cmd[MAX_PATH + 160];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD w;

    ResetEvent(g_in_call);
    ResetEvent(g_go);
    ResetEvent(g_done);
    g_imp_status = 0xdeadbeef;
    g_token_error = 0xdeadbeef;

    GetModuleFileNameA(NULL, exe, MAX_PATH);
    sprintf(cmd, "\"%s\" ImpersonateClientGone client %s %s", exe, protseq, endpoint);
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "%s: CreateProcess failed: %lu\n", protseq, GetLastError());
        return;
    }
    w = WaitForSingleObject(g_in_call, 20000);
    ok(w == WAIT_OBJECT_0, "%s: the call did not arrive (%lu)\n", protseq, w);
    TerminateProcess(pi.hProcess, 1);
    WaitForSingleObject(pi.hProcess, 10000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (w != WAIT_OBJECT_0)
    {
        SetEvent(g_go);
        return;
    }
    Sleep(500);
    SetEvent(g_go);
    w = WaitForSingleObject(g_done, 20000);
    ok(w == WAIT_OBJECT_0, "%s: the routine did not finish (%lu)\n", protseq, w);
    if (w != WAIT_OBJECT_0)
        return;
    ok(g_imp_status == RPC_S_NO_CONTEXT_AVAILABLE, "%s: RpcImpersonateClient %ld\n", protseq, g_imp_status);
    ok(g_token_error == ERROR_NO_TOKEN, "%s: a thread token after the impersonation (%lu)\n", protseq, g_token_error);
}

START_TEST(ImpersonateClientGone)
{
    char lrpc_endpoint[64], pipe_endpoint[64];
    RPC_STATUS status;
    char **argv;
    int argc = winetest_get_mainargs(&argv);

    if (argc >= 5 && !strcmp(argv[2], "client"))
        ExitProcess(run_client(argv[3], argv[4]));

    g_in_call = CreateEventA(NULL, TRUE, FALSE, NULL);
    g_go = CreateEventA(NULL, TRUE, FALSE, NULL);
    g_done = CreateEventA(NULL, TRUE, FALSE, NULL);

    sprintf(lrpc_endpoint, "rpcrt4_impgone_%lu", GetCurrentProcessId());
    sprintf(pipe_endpoint, "\\pipe\\rpcrt4_impgone_%lu", GetCurrentProcessId());
    init_interface();
    status = RpcServerUseProtseqEpA((RPC_CSTR)"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)lrpc_endpoint, NULL);
    ok(status == RPC_S_OK, "ncalrpc endpoint: %ld\n", status);
    status = RpcServerUseProtseqEpA((RPC_CSTR)"ncacn_np", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)pipe_endpoint, NULL);
    ok(status == RPC_S_OK, "ncacn_np endpoint: %ld\n", status);
    status = RpcServerRegisterIf2((RPC_IF_HANDLE)&server_if, NULL, NULL, RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH,
                                  RPC_C_LISTEN_MAX_CALLS_DEFAULT, (UINT)-1, NULL);
    ok(status == RPC_S_OK, "RpcServerRegisterIf2: %ld\n", status);
    status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    ok(status == RPC_S_OK, "RpcServerListen: %ld\n", status);
    if (status == RPC_S_OK)
    {
        test_client_gone("ncalrpc", lrpc_endpoint);
        test_client_gone("ncacn_np", pipe_endpoint);
    }
    RpcServerUnregisterIf((RPC_IF_HANDLE)&server_if, NULL, FALSE);
    CloseHandle(g_in_call);
    CloseHandle(g_go);
    CloseHandle(g_done);
}
