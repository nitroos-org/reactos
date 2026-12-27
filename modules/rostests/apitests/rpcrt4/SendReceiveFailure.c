/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A call that fails in I_RpcSendReceive takes the buffer of the message: many such calls do not make the
 *              process grow when the caller does not free it. The test never frees after a failure, nor looks at the
 *              message then: a program that did so was seen to die on Windows 10
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#include <stdio.h>
#include <windows.h>
#include <rpc.h>
#include <rpcdcep.h>
#include <psapi.h>

#define BUFFER_SIZE 0x10000
#define WARM_UP     10
#define CALLS       100
#define GROWTH_MAX  (BUFFER_SIZE * CALLS / 4)

static const RPC_SYNTAX_IDENTIFIER NdrSyntax =
{
    { 0x8A885D04, 0x1CEB, 0x11C9, { 0x9F, 0xE8, 0x08, 0x00, 0x2B, 0x10, 0x48, 0x60 } }, { 2, 0 }
};

static RPC_SERVER_INTERFACE ServerIf;
static RPC_CLIENT_INTERFACE ClientIf;
static RPC_DISPATCH_TABLE DispatchTable;
static CHAR Endpoint[64];
static volatile LONG Served;
static volatile RPC_STATUS FailWith;    /* what the server routine raises, RPC_S_OK: it returns */

static void WINAPI Dispatch(PRPC_MESSAGE Message)
{
    InterlockedIncrement(&Served);
    if (FailWith != RPC_S_OK)
        RpcRaiseException(FailWith);
    Message->BufferLength = sizeof(LONG);
    if (I_RpcGetBuffer(Message) == RPC_S_OK)
        *(LONG *)Message->Buffer = 0;
}

static BOOL StartServer(void)
{
    static RPC_DISPATCH_FUNCTION Function = (RPC_DISPATCH_FUNCTION)Dispatch;
    static const GUID Id = { 0x9a4be0d1, 0x55c2, 0x4b7e, { 0xa1, 0x0c, 0x6d, 0x38, 0xe4, 0x72, 0x19, 0x5f } };
    RPC_STATUS Status;

    DispatchTable.DispatchTableCount = 1;
    DispatchTable.DispatchTable = &Function;
    ServerIf.Length = sizeof(ServerIf);
    ServerIf.InterfaceId.SyntaxGUID = Id;
    ServerIf.InterfaceId.SyntaxVersion.MajorVersion = 1;
    ServerIf.TransferSyntax = NdrSyntax;
    ServerIf.DispatchTable = &DispatchTable;
    ClientIf.Length = sizeof(ClientIf);
    ClientIf.InterfaceId = ServerIf.InterfaceId;
    ClientIf.TransferSyntax = NdrSyntax;

    sprintf(Endpoint, "\\pipe\\rpcrt4_sendreceive_%lu", GetCurrentProcessId());
    Status = RpcServerUseProtseqEpA((RPC_CSTR)"ncacn_np", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)Endpoint, NULL);
    ok_eq_hex(Status, RPC_S_OK);
    Status = RpcServerRegisterIf2((RPC_IF_HANDLE)&ServerIf, NULL, NULL, 0, RPC_C_LISTEN_MAX_CALLS_DEFAULT, (UINT)-1, NULL);
    ok_eq_hex(Status, RPC_S_OK);
    Status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    ok_eq_hex(Status, RPC_S_OK);
    return Status == RPC_S_OK;
}

static RPC_STATUS Call(RPC_BINDING_HANDLE Binding)
{
    RPC_MESSAGE Message;
    RPC_STATUS Status;

    ZeroMemory(&Message, sizeof(Message));
    Message.Handle = Binding;
    Message.RpcInterfaceInformation = &ClientIf;
    Message.DataRepresentation = 0x10;
    Message.BufferLength = BUFFER_SIZE;
    Status = I_RpcGetBuffer(&Message);
    if (Status != RPC_S_OK)
    {
        ok(FALSE, "I_RpcGetBuffer: %ld\n", Status);
        return Status;
    }
    FillMemory(Message.Buffer, BUFFER_SIZE, 0x5a);
    Status = I_RpcSendReceive(&Message);
    if (Status == RPC_S_OK)
        I_RpcFreeBuffer(&Message);
    return Status;
}

static SIZE_T PrivateBytes(void)
{
    PROCESS_MEMORY_COUNTERS Counters;

    ZeroMemory(&Counters, sizeof(Counters));
    Counters.cb = sizeof(Counters);
    ok(GetProcessMemoryInfo(GetCurrentProcess(), &Counters, sizeof(Counters)), "GetProcessMemoryInfo: %lu\n", GetLastError());
    return Counters.PagefileUsage;
}

static void TestCalls(RPC_BINDING_HANDLE Binding, PCSTR What, RPC_STATUS Raised)
{
    LONG Before = Served, Wrong = 0;
    SIZE_T Start = 0, End;
    int i;

    FailWith = Raised;
    for (i = 0; i < WARM_UP + CALLS; i++)
    {
        if (i == WARM_UP)
            Start = PrivateBytes();
        if ((Call(Binding) == RPC_S_OK) != (Raised == RPC_S_OK))
            Wrong++;
    }
    End = PrivateBytes();
    FailWith = RPC_S_OK;
    ok(Wrong == 0, "%s: %ld calls ended otherwise\n", What, Wrong);
    ok(Served - Before == WARM_UP + CALLS, "%s: %ld calls reached the server\n", What, Served - Before);
    ok(End < Start + GROWTH_MAX, "%s: the process grew by %Iu bytes in %d calls of %d\n", What, End - Start, CALLS, BUFFER_SIZE);
}

START_TEST(SendReceiveFailure)
{
    RPC_BINDING_HANDLE Binding = NULL;
    RPC_CSTR String = NULL;
    RPC_STATUS Status;

    if (!StartServer())
    {
        skip("no server\n");
        return;
    }
    Status = RpcStringBindingComposeA(NULL, (RPC_CSTR)"ncacn_np", NULL, (RPC_CSTR)Endpoint, NULL, &String);
    ok_eq_hex(Status, RPC_S_OK);
    Status = RpcBindingFromStringBindingA(String, &Binding);
    ok_eq_hex(Status, RPC_S_OK);
    RpcStringFreeA(&String);
    if (Status != RPC_S_OK)
        return;

    TestCalls(Binding, "calls that work", RPC_S_OK);
    TestCalls(Binding, "a routine that raises ERROR_ACCESS_DENIED", ERROR_ACCESS_DENIED);
    TestCalls(Binding, "a routine that raises a code of its own", 0xE0000001);
    /* the binding is as good as before */
    TestCalls(Binding, "calls that work, after the others", RPC_S_OK);

    Status = RpcBindingFree(&Binding);
    ok_eq_hex(Status, RPC_S_OK);
    RpcMgmtStopServerListening(NULL);
    RpcServerUnregisterIf((RPC_IF_HANDLE)&ServerIf, NULL, FALSE);
}
