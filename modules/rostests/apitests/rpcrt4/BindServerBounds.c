/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A bind whose context element list is cut short is refused by the server without reading the
 *              element header it does not hold
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A client written by hand on a named pipe sends binds to the RPC server of this process: the list of presentation
 * context elements is cut inside an element, ends exactly at an element boundary while the packet announces more
 * elements, or names more transfer syntaxes than it holds. The server must answer none of them with a bind_ack
 * (a bind_nack or a closed pipe) and must stay alive: a well formed bind on a new connection is accepted. The rows
 * run in a child under page heap (see RunUnderPageHeap), where the receive buffer of a bind whose elements end on a
 * multiple of 16 ends at a guard page: the element that starts at the end then has its syntax count read from the
 * guard page, and the server faults.
 */

#include <apitest.h>

#include <stdio.h>
#include <string.h>
#include <windows.h>
#include <rpc.h>
#include <rpcdce.h>
#include <rpcndr.h>

#include "pageheap.inc"

#define PKT_BIND     11
#define PKT_BIND_ACK 12
#define PKT_BIND_NACK 13

RPC_IF_HANDLE prim_handle_server_ifspec(void);

#pragma pack(push, 1)
typedef struct
{
    unsigned char rpc_ver, rpc_ver_minor, ptype, flags;
    unsigned char drep[4];
    unsigned short frag_len, auth_len;
    unsigned int call_id;
    unsigned short max_tsize, max_rsize;
    unsigned int assoc_gid;
    unsigned char num_elements, padding[3];
} BIND_HDR;

typedef struct
{
    unsigned short context_id;
    unsigned char num_syntaxes, reserved;
    GUID abstract_guid;
    unsigned short abstract_major, abstract_minor;
    struct { GUID guid; unsigned short major, minor; } transfer[8];
} ELEMENT;
#pragma pack(pop)

#define ELEMENT_HEADER 24
#define SYNTAX_SIZE 20

/* the interface of primitive_handle.c: 5ec0ac10-4321-1234-0000-000000000011 version 1.0 */
static const GUID AbstractGuid = { 0x5ec0ac10, 0x4321, 0x1234, { 0, 0, 0, 0, 0, 0, 0, 0x11 } };
/* NDR: 8a885d04-1ceb-11c9-9fe8-08002b104860 version 2.0 */
static const GUID NdrGuid = { 0x8a885d04, 0x1ceb, 0x11c9, { 0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60 } };

static void FillElement(ELEMENT *Element, unsigned Syntaxes)
{
    unsigned i;

    memset(Element, 0, sizeof(*Element));
    Element->num_syntaxes = (unsigned char)Syntaxes;
    Element->abstract_guid = AbstractGuid;
    Element->abstract_major = 1;
    for (i = 0; i < Syntaxes && i < 8; i++)
    {
        Element->transfer[i].guid = NdrGuid;
        Element->transfer[i].major = 2;
    }
}

/* Sends a bind that announces Announced elements and carries Body[0..BodyLength) as their data. Returns the packet type
   of the answer, 0 for a closed pipe or no answer, -1 when the pipe cannot be opened */
static int SendBind(const char *Pipe, unsigned Announced, const BYTE *Body, DWORD BodyLength)
{
    BYTE Packet[512], Answer[1024];
    BIND_HDR *Hdr = (BIND_HDR *)Packet;
    HANDLE File;
    DWORD Written, Read;
    int Type = 0;

    memset(Packet, 0, sizeof(Packet));
    Hdr->rpc_ver = 5;
    Hdr->ptype = PKT_BIND;
    Hdr->flags = 3;
    Hdr->drep[0] = 0x10;
    Hdr->frag_len = (unsigned short)(sizeof(*Hdr) + BodyLength);
    Hdr->call_id = 1;
    Hdr->max_tsize = 4280;
    Hdr->max_rsize = 4280;
    Hdr->num_elements = (unsigned char)Announced;
    memcpy(Packet + sizeof(*Hdr), Body, BodyLength);

    File = CreateFileA(Pipe, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return -1;
    if (WriteFile(File, Packet, Hdr->frag_len, &Written, NULL) &&
        ReadFile(File, Answer, sizeof(Answer), &Read, NULL) && Read >= 3)
        Type = Answer[2];
    CloseHandle(File);
    return Type;
}

static void Row(const char *Pipe, const char *What, unsigned Announced, const BYTE *Body, DWORD BodyLength)
{
    int Type = SendBind(Pipe, Announced, Body, BodyLength);

    ok(Type != -1, "%s: pipe cannot be opened (%lu)\n", What, GetLastError());
    ok(Type != PKT_BIND_ACK, "%s: the server answered with a bind_ack\n", What);
}

static void RunRows(void)
{
    char Endpoint[64], Pipe[128];
    ELEMENT Element;
    BYTE Body[512];
    RPC_STATUS Status;
    int Type;
    unsigned Cut;

    sprintf(Endpoint, "\\pipe\\r19bindsrv_%lu", GetCurrentProcessId());
    sprintf(Pipe, "\\\\.%s", Endpoint);
    Status = RpcServerUseProtseqEpA((RPC_CSTR)"ncacn_np", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)Endpoint, NULL);
    ok(Status == RPC_S_OK, "RpcServerUseProtseqEp: %ld\n", Status);
    if (Status != RPC_S_OK)
        return;
    Status = RpcServerRegisterIf(prim_handle_server_ifspec(), NULL, NULL);
    ok(Status == RPC_S_OK, "RpcServerRegisterIf: %ld\n", Status);
    Status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    ok(Status == RPC_S_OK || Status == RPC_S_ALREADY_LISTENING, "RpcServerListen: %ld\n", Status);

    /* control: one element with one syntax is accepted */
    FillElement(&Element, 1);
    memcpy(Body, &Element, ELEMENT_HEADER + SYNTAX_SIZE);
    Type = SendBind(Pipe, 1, Body, ELEMENT_HEADER + SYNTAX_SIZE);
    ok(Type == PKT_BIND_ACK, "control: the bind of the registered interface got packet type %d\n", Type);

    /* cut inside the first element: the header (24 bytes) and then its syntaxes */
    FillElement(&Element, 2);
    memcpy(Body, &Element, ELEMENT_HEADER + 2 * SYNTAX_SIZE);
    for (Cut = 0; Cut < ELEMENT_HEADER + 2 * SYNTAX_SIZE; Cut += (Cut < ELEMENT_HEADER ? 2 : 4))
    {
        char What[64];

        sprintf(What, "one element cut at %u of %u bytes", Cut, ELEMENT_HEADER + 2 * SYNTAX_SIZE);
        Row(Pipe, What, 1, Body, Cut);
    }

    /* the element list ends at 64 bytes (a multiple of 16), the packet announces a second element that starts at the
       end: its header is not there */
    Row(Pipe, "second element missing (the data ends at 64)", 2, Body, ELEMENT_HEADER + 2 * SYNTAX_SIZE);
    Row(Pipe, "ten elements announced, one sent", 10, Body, ELEMENT_HEADER + 2 * SYNTAX_SIZE);

    /* more syntaxes named than the packet holds */
    FillElement(&Element, 8);
    Element.num_syntaxes = 200;
    memcpy(Body, &Element, ELEMENT_HEADER + 2 * SYNTAX_SIZE);
    Row(Pipe, "200 syntaxes named, 2 held", 1, Body, ELEMENT_HEADER + 2 * SYNTAX_SIZE);

    /* the server is still there */
    FillElement(&Element, 1);
    memcpy(Body, &Element, ELEMENT_HEADER + SYNTAX_SIZE);
    Type = SendBind(Pipe, 1, Body, ELEMENT_HEADER + SYNTAX_SIZE);
    ok(Type == PKT_BIND_ACK, "after the bad binds: the bind of the registered interface got packet type %d\n", Type);

    RpcServerUnregisterIf(prim_handle_server_ifspec(), NULL, FALSE);
}

START_TEST(BindServerBounds)
{
    if (RunUnderPageHeap("BindServerBounds"))
        return;
    RunRows();
}
