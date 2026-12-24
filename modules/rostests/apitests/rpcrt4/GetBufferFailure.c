/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     I_RpcGetBuffer that fails leaves no buffer in the message
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10.0.19045 (64 and 32 bit, 4 bytes and 64 KB): I_RpcGetBuffer for an interface that the server
 * does not have gives RPC_S_UNKNOWN_IF, and Buffer is NULL.
 */

#include <apitest.h>

#include <stdio.h>
#include <windows.h>
#include <rpc.h>
#include <rpcdcep.h>

static const RPC_SYNTAX_IDENTIFIER NdrSyntax =
{
    { 0x8A885D04, 0x1CEB, 0x11C9, { 0x9F, 0xE8, 0x08, 0x00, 0x2B, 0x10, 0x48, 0x60 } }, { 2, 0 }
};
static const GUID Known = { 0x5ec0ad31, 0x4321, 0x1234, { 0, 0, 0, 0, 0, 0, 0, 1 } };
static const GUID NotThere = { 0x5ec0ad31, 0x4321, 0x1234, { 0, 0, 0, 0, 0, 0, 0, 2 } };

static void WINAPI Dispatch(PRPC_MESSAGE Message)
{
    Message->BufferLength = 4;
    I_RpcGetBuffer(Message);
}

static void GetBuffer(RPC_BINDING_HANDLE Binding, const GUID *Interface, ULONG Length, RPC_STATUS Expected)
{
    RPC_CLIENT_INTERFACE Client;
    RPC_MESSAGE Message;
    RPC_STATUS Status;

    ZeroMemory(&Client, sizeof(Client));
    Client.Length = sizeof(Client);
    Client.InterfaceId.SyntaxGUID = *Interface;
    Client.InterfaceId.SyntaxVersion.MajorVersion = 1;
    Client.TransferSyntax = NdrSyntax;
    ZeroMemory(&Message, sizeof(Message));
    Message.Handle = Binding;
    Message.RpcInterfaceInformation = &Client;
    Message.DataRepresentation = 0x10;
    Message.BufferLength = Length;
    Status = I_RpcGetBuffer(&Message);
    ok(Status == Expected, "%lu bytes: status %ld, expected %ld\n", Length, Status, Expected);
    if (Status == RPC_S_OK)
    {
        ok(Message.Buffer != NULL, "%lu bytes: no buffer\n", Length);
        I_RpcFreeBuffer(&Message);
    }
    else
        ok(Message.Buffer == NULL, "%lu bytes: the buffer is %p after a failure\n", Length, Message.Buffer);
}

START_TEST(GetBufferFailure)
{
    static RPC_DISPATCH_FUNCTION Function = (RPC_DISPATCH_FUNCTION)Dispatch;
    RPC_DISPATCH_TABLE Table;
    RPC_SERVER_INTERFACE Server;
    RPC_BINDING_HANDLE Binding = NULL;
    RPC_CSTR String = NULL;
    CHAR Endpoint[64];
    RPC_STATUS Status;

    ZeroMemory(&Table, sizeof(Table));
    Table.DispatchTableCount = 1;
    Table.DispatchTable = &Function;
    ZeroMemory(&Server, sizeof(Server));
    Server.Length = sizeof(Server);
    Server.InterfaceId.SyntaxGUID = Known;
    Server.InterfaceId.SyntaxVersion.MajorVersion = 1;
    Server.TransferSyntax = NdrSyntax;
    Server.DispatchTable = &Table;

    sprintf(Endpoint, "\\pipe\\rpcrt4_getbuffer_%lu", GetCurrentProcessId());
    Status = RpcServerUseProtseqEpA((RPC_CSTR)"ncacn_np", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)Endpoint, NULL);
    ok_eq_hex(Status, RPC_S_OK);
    Status = RpcServerRegisterIf2((RPC_IF_HANDLE)&Server, NULL, NULL, 0, RPC_C_LISTEN_MAX_CALLS_DEFAULT, (UINT)-1, NULL);
    ok_eq_hex(Status, RPC_S_OK);
    Status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    ok_eq_hex(Status, RPC_S_OK);

    Status = RpcStringBindingComposeA(NULL, (RPC_CSTR)"ncacn_np", NULL, (RPC_CSTR)Endpoint, NULL, &String);
    ok_eq_hex(Status, RPC_S_OK);
    Status = RpcBindingFromStringBindingA(String, &Binding);
    ok_eq_hex(Status, RPC_S_OK);
    RpcStringFreeA(&String);
    if (Status == RPC_S_OK)
    {
        GetBuffer(Binding, &Known, 4, RPC_S_OK);
        GetBuffer(Binding, &NotThere, 4, RPC_S_UNKNOWN_IF);
        GetBuffer(Binding, &NotThere, 65536, RPC_S_UNKNOWN_IF);
        GetBuffer(Binding, &Known, 4, RPC_S_OK);
        RpcBindingFree(&Binding);
    }

    RpcMgmtStopServerListening(NULL);
    RpcServerUnregisterIf((RPC_IF_HANDLE)&Server, NULL, FALSE);
}
