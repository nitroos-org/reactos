/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A packet whose authentication length is larger than its fragment is a protocol error, it does not
 *              ask for a buffer of about 4 GB
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A server on a named pipe answers the bind of the client with a bind_ack whose auth_len is larger than what is
 * left of the fragment after the header (the length of the data is then fragment - header - verifier, which wraps).
 * The client must refuse the packet with RPC_S_PROTOCOL_ERROR; it must not try to allocate the wrapped length (an
 * allocation that fails ends the call with a memory error instead).
 */

#include <apitest.h>

#include <stdio.h>
#include <windows.h>
#include <rpc.h>
#include <rpcdce.h>
#include <rpcndr.h>

#include "primitive_handle_c.h"

#define PKT_BIND_ACK 12

#pragma pack(push, 1)
typedef struct
{
    unsigned char rpc_ver, rpc_ver_minor, ptype, flags;
    unsigned char drep[4];
    unsigned short frag_len, auth_len;
    unsigned int call_id;
} PDU_COMMON;
#pragma pack(pop)

typedef struct
{
    char Endpoint[64];
    HANDLE Pipe;
    BYTE Pdu[512];
    DWORD PduLength;
    volatile LONG BytesAfterAck;
} FAKE_SERVER;

static BOOL ReadPdu(HANDLE Pipe, BYTE *Buffer, DWORD Size, DWORD *Length)
{
    DWORD Got = 0, Read;
    PDU_COMMON *Hdr = (PDU_COMMON *)Buffer;

    while (Got < sizeof(*Hdr))
    {
        if (!ReadFile(Pipe, Buffer + Got, Size - Got, &Read, NULL) || !Read)
            return FALSE;
        Got += Read;
    }
    while (Got < Hdr->frag_len && Got < Size)
    {
        if (!ReadFile(Pipe, Buffer + Got, Size - Got, &Read, NULL) || !Read)
            return FALSE;
        Got += Read;
    }
    *Length = Got;
    return TRUE;
}

static DWORD WINAPI FakeServerThread(PVOID Param)
{
    FAKE_SERVER *Server = Param;
    BYTE Bind[1024], Extra[1024];
    DWORD BindLength, Written, Read;

    if (!ConnectNamedPipe(Server->Pipe, NULL) && GetLastError() != ERROR_PIPE_CONNECTED)
        return 1;
    if (ReadPdu(Server->Pipe, Bind, sizeof(Bind), &BindLength))
    {
        ((PDU_COMMON *)Server->Pdu)->call_id = ((PDU_COMMON *)Bind)->call_id;
        WriteFile(Server->Pipe, Server->Pdu, Server->PduLength, &Written, NULL);
        /* what the client sends after the answer (the request, when it took the bind_ack); the pipe is cut after it,
           so that a client that waits for the answer to its request gives up */
        if (ReadFile(Server->Pipe, Extra, sizeof(Extra), &Read, NULL) && Read)
            InterlockedExchangeAdd(&Server->BytesAfterAck, Read);
        DisconnectNamedPipe(Server->Pipe);
    }
    return 0;
}

/* the bind_ack: 24 bytes of header, then Body[0..BodyLength) */
static void BuildBindAck(FAKE_SERVER *Server, const BYTE *Body, DWORD BodyLength)
{
    PDU_COMMON *Hdr = (PDU_COMMON *)Server->Pdu;

    memset(Server->Pdu, 0, sizeof(Server->Pdu));
    Hdr->rpc_ver = 5;
    Hdr->ptype = PKT_BIND_ACK;
    Hdr->flags = 3; /* first and last fragment */
    Hdr->drep[0] = 0x10;
    Hdr->frag_len = (unsigned short)(24 + BodyLength);
    *(unsigned short *)(Server->Pdu + 16) = 4280;
    *(unsigned short *)(Server->Pdu + 18) = 4280;
    *(unsigned int *)(Server->Pdu + 20) = 1;
    memcpy(Server->Pdu + 24, Body, BodyLength);
    Server->PduLength = 24 + BodyLength;
}

static DWORD CallThroughFake(FAKE_SERVER *Server, LONG *AfterAck)
{
    char Binding[128];
    handle_t Handle = NULL;
    HANDLE Thread;
    DWORD Code = 0;
    int Result;

    sprintf(Binding, "ncacn_np:[\\\\pipe\\\\%s]", Server->Endpoint);
    Thread = CreateThread(NULL, 0, FakeServerThread, Server, 0, NULL);
    if (RpcBindingFromStringBindingA((RPC_CSTR)Binding, &Handle) != RPC_S_OK)
        return 0xffff0001;
    RpcTryExcept
    {
        Result = prim_val(Handle, 1, 2);
        (void)Result;
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Code = RpcExceptionCode();
    }
    RpcEndExcept
    RpcBindingFree(&Handle);
    CloseHandle(Server->Pipe);
    Server->Pipe = INVALID_HANDLE_VALUE;
    WaitForSingleObject(Thread, 10000);
    CloseHandle(Thread);
    *AfterAck = Server->BytesAfterAck;
    return Code;
}

static DWORD RunRow(unsigned Id, DWORD FragLength, unsigned short AuthLength)
{
    FAKE_SERVER Server = { { 0 } };
    BYTE Body[32] = { 0 };
    char Name[128];
    LONG AfterAck;

    sprintf(Server.Endpoint, "r19auth_%lu_%u", GetCurrentProcessId(), Id);
    sprintf(Name, "\\\\.\\pipe\\%s", Server.Endpoint);
    Server.Pipe = CreateNamedPipeA(Name, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 4096, 4096,
                                   0, NULL);
    if (Server.Pipe == INVALID_HANDLE_VALUE)
    {
        ok(0, "row %u: no pipe (%lu)\n", Id, GetLastError());
        return 0xffff0002;
    }
    /* a bind_ack of FragLength bytes in all, with the authentication length of the header set to AuthLength */
    BuildBindAck(&Server, Body, FragLength - 24);
    ((PDU_COMMON *)Server.Pdu)->auth_len = AuthLength;
    return CallThroughFake(&Server, &AfterAck);
}

START_TEST(PduAuthLenBounds)
{
    static const struct { DWORD FragLength; unsigned short AuthLength; } Rows[] =
    {
        { 24, 1 }, { 24, 200 }, { 24, 0xffff }, { 28, 100 }, { 40, 40 }, { 40, 33 }, { 56, 0xfff0 },
    };
    unsigned i;

    for (i = 0; i < ARRAYSIZE(Rows); i++)
    {
        DWORD Code = RunRow(i, Rows[i].FragLength, Rows[i].AuthLength);

        ok(Code == RPC_S_PROTOCOL_ERROR, "row %u (fragment %lu bytes, auth_len %u): call raised %lu, expected %lu\n",
           i, Rows[i].FragLength, Rows[i].AuthLength, Code, (DWORD)RPC_S_PROTOCOL_ERROR);
    }
}
