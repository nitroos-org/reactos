/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A bind_ack that is shorter than its own fields makes the client fail the bind, it does not read past
 *              the received data
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A server on a named pipe answers the bind of the client with a bind_ack whose body (the secondary address string
 * and the result list) is cut at every length, or names an address string longer than the packet. The client
 * must fail the call with RPC_S_PROTOCOL_ERROR when the packet cannot hold the address string, and with another
 * error when only the result list is missing; it must never read the length, the result count or the result from
 * beyond the data. The rows run in a child under page heap (see RunUnderPageHeap), where every receive buffer ends at a
 * guard page, so such a read faults.
 */

#include <apitest.h>

#include <stdio.h>
#include <windows.h>
#include <rpc.h>
#include <rpcdce.h>
#include <rpcndr.h>

#include "primitive_handle_c.h"

#include "pageheap.inc"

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

/* the complete body: the address string (length 0, padded to 4), one result (accepted, NDR) */
static void FullBody(BYTE *Body, unsigned short AddressLength)
{
    static const BYTE Ndr[20] = { 0x04, 0x5d, 0x88, 0x8a, 0xeb, 0x1c, 0xc9, 0x11, 0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60,
                                  2, 0, 0, 0 };
    memset(Body, 0, 32);
    *(unsigned short *)Body = AddressLength;
    Body[4] = 1; /* num_results */
    memcpy(Body + 12, Ndr, sizeof(Ndr));
}

static DWORD RunRow(unsigned Id, unsigned short AddressLength, DWORD BodyLength, LONG *AfterAck)
{
    FAKE_SERVER Server = { { 0 } };
    BYTE Body[32];
    char Name[128];

    sprintf(Server.Endpoint, "r19ack_%lu_%u", GetCurrentProcessId(), Id);
    sprintf(Name, "\\\\.\\pipe\\%s", Server.Endpoint);
    Server.Pipe = CreateNamedPipeA(Name, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 4096, 4096,
                                   0, NULL);
    if (Server.Pipe == INVALID_HANDLE_VALUE)
    {
        ok(0, "row %u: no pipe (%lu)\n", Id, GetLastError());
        return 0xffff0002;
    }
    FullBody(Body, AddressLength);
    BuildBindAck(&Server, Body, BodyLength);
    return CallThroughFake(&Server, AfterAck);
}

static void Row(unsigned Id, unsigned short AddressLength, DWORD BodyLength, DWORD Expected)
{
    LONG AfterAck;
    DWORD Code = RunRow(Id, AddressLength, BodyLength, &AfterAck);

    ok(Code == Expected, "row %u (address length %u, body %lu bytes): call raised %lu, expected %lu\n",
       Id, AddressLength, BodyLength, Code, Expected);
    ok(AfterAck == 0, "row %u: the client sent %ld bytes after a bind_ack it should have refused\n", Id, AfterAck);
}

static void RunRows(void)
{
    DWORD n;
    unsigned Id = 0;

    /* cut inside the address string and its padding: not a bind_ack the client can read (RPC_S_PROTOCOL_ERROR) */
    for (n = 0; n < 4; n++)
        Row(Id++, 0, n, RPC_S_PROTOCOL_ERROR);
    /* the address string is there, the result list is not or not whole: RPC_S_CALL_FAILED_DNE is what the result
       size check has always answered */
    for (n = 4; n < 32; n++)
        Row(Id++, 0, n, RPC_S_CALL_FAILED_DNE);
    /* an address string longer than the packet: the results would be at an address beyond the data */
    Row(Id++, 0x20, 16, RPC_S_PROTOCOL_ERROR);
    Row(Id++, 0x20, 32, RPC_S_PROTOCOL_ERROR);
    Row(Id++, 0xffff, 16, RPC_S_PROTOCOL_ERROR);
    Row(Id++, 0xffff, 32, RPC_S_PROTOCOL_ERROR);

    /* control: the whole bind_ack is taken, the client goes on and sends its request */
    {
        LONG AfterAck;
        DWORD Code = RunRow(Id++, 0, 32, &AfterAck);

        ok(AfterAck > 0, "control: the client sent nothing after a complete bind_ack (call raised %lu)\n", Code);
    }
}

START_TEST(BindAckBounds)
{
    if (RunUnderPageHeap("BindAckBounds"))
        return;
    RunRows();
}
